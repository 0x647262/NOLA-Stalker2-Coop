#include "s2m_save.h"
#include "s2m_evstream.h"
#include "nola_fastcdc.h"
#include "s2m_lshold_logic.h"
#include "s2m_vault.h"
#include "s2m_vault_meta.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace s2m_save;

namespace
{
struct TimelineStub
{
    int calls = 0;
    std::string cid;
    int kh = -1;
    bool busy = false;
} g_tlStub;
} // namespace

namespace s2m_vault
{
void host_set_timeline(const std::string &cid, int kh, bool loadBusy)
{
    ++g_tlStub.calls;
    g_tlStub.cid = cid;
    g_tlStub.kh = kh;
    g_tlStub.busy = loadBusy;
}
} // namespace s2m_vault

static std::string unesc(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            char c = s[++i];
            if (c == 'n')
                o += '\n';
            else if (c == 't')
                o += '\t';
            else if (c == 'r')
                o += '\r';
            else if (c == 's')
                o += ' ';
            else
                o += c;
        }
        else
            o += s[i];
    }
    return o;
}

static bool rawRead(const fs::path &p, std::string &out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
static bool rawWrite(const fs::path &p, const std::string &d)
{
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f)
            return false;
        f.write(d.data(), (std::streamsize)d.size());
        if (!f)
            return false;
    }
    fs::remove(p, ec);
    fs::rename(tmp, p, ec);
    return !ec;
}

struct World : Env
{
    fs::path root;
    std::ostream *out = &std::cout;
    double t = 0;
    bool host = false;
    std::map<std::string, double> flags;
    std::map<std::string, std::string> flagTxt;
    Id pw = 0;
    std::map<std::string, int> inv;
    std::map<std::string, int> loaded;
    double cash = 0;
    V3 lpos, rpos;
    bool hasR = false;
    std::map<std::string, std::string> parts;
    int pst = 0, psess = 0;
    bool plive = true;
    std::optional<std::string> stamp = std::string("STEAM=1:1;NULL=-");
    bool savedir = true;
    bool saveOk = true, loadOk = true, createOk = true, pullOk = true;
    int kh = 0;
    int loadN = 0;
    std::string loadGuid = "none";
    std::optional<long long> gen;
    std::optional<std::set<std::string>> qtab;
    bool busy = false, frozen = false, rcine = false, down = false, emns = false;
    int held = 0;
    int mm = 1;
    std::string sxState = "none", sxId, sxItems, sxQs, sxHand = "-", sxW;
    double sxMoney = 0;
    std::string sxInSt = "none", sxInD = "-";
    bool sxInstOk = false;
    std::string sxInstG, sxInstCid;
    int sxInstKh = -1;
    bool sxSnapOk = true;
    std::string sxSnapId = "SX1", sxSnapHand = "-";
    int sxSnapN = 0;
    double sxSnapMoney = 0;
    bool sxSnapReused = false;
    std::vector<std::string> wants;
    bool wpHave = false;
    std::string wpFile, wpCid;
    int wpKh = -1, wpHs = -1;
    std::string wspSt = "none", wspD = "-";
    int wspCancelN = 0;
    int saveInfoN = 0;
    int saveListN = 0;
    int statTailN = 0;
    bool svAsync = false;
    bool svScanReady = false;
    uint64_t svScanSeq = 0;
    int svScanStartN = 0;
    int svScanPollN = 0;
    Env::SvScanResult svScanNext;
    int wpLastN = 0;
    int emSaveEndN = 0;
    int joinParkDropN = 0;
    int eqReads = 0;
    bool wpAsync = false;
    uint64_t wpStartSeq = 0;
    int wpPollN = 0;
    bool wpPollDone = false;
    bool wpPollOk = true;
    std::string wpPollGuid = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    int vaultLoadN = 0;
    bool lsholdBusyFlag = false;
    int lsholdRearmN = 0;
    int loadLastSaveN = 0;
    bool alive = true;
    bool wpTakeOk = false;
    int wpTakeKh = -1, wpTakeHs = -1;
    std::string wpTakeCid;
    long long wpTakeSz = 100;
    bool hostUp = true;
    bool metaReady = false;
    int metaProbeN = 0;

    std::string mask(std::string s)
    {
        for (size_t i = 0; i < wants.size(); ++i)
        {
            const std::string &id = wants[i];
            if (id.empty())
                continue;
            size_t p;
            while ((p = s.find(id)) != std::string::npos)
                s.replace(p, id.size(), "REQ" + std::to_string(i + 1));
        }
        return s;
    }
    void stub(const std::string &s)
    {
        *out << "STUB " << mask(s) << "\n";
    }
    fs::path br(const std::string &n)
    {
        return root / "B" / n;
    }
    std::string savedRoot()
    {
        return (root / "saved").string() + "\\";
    }

    double now() override
    {
        return t;
    }
    double flag(const char *key, double def) override
    {
        auto it = flags.find(key);
        return it == flags.end() ? def : it->second;
    }
    std::string flagText(const char *key, const char *def) override
    {
        auto it = flagTxt.find(key);
        return it == flagTxt.end() ? std::string(def) : it->second;
    }
    bool isHost() override
    {
        return host;
    }
    void log(const std::string &line) override
    {
        *out << "LOG " << mask(line) << "\n";
    }
    bool readText(const std::string &name, std::string &o) override
    {
        if (name == "s2u_equip.tsv")
            ++eqReads;
        std::string d;
        if (!rawRead(br(name), d))
            return false;
        o.clear();
        for (size_t i = 0; i < d.size(); ++i)
            if (!(d[i] == '\r' && i + 1 < d.size() && d[i + 1] == '\n'))
                o += d[i];
        return true;
    }
    bool writeText(const std::string &name, const std::string &text) override
    {
        std::string d;
        for (char c : text)
        {
            if (c == '\n')
                d += '\r';
            d += c;
        }
        return rawWrite(br(name), d);
    }
    bool writeBin(const std::string &name, const std::string &bytes) override
    {
        return rawWrite(br(name), bytes);
    }
    bool readAbs(const std::string &path, std::string &o, bool bin) override
    {
        std::string d;
        if (!rawRead(fs::path(path), d))
            return false;
        if (bin)
        {
            o = d;
            return true;
        }
        o.clear();
        for (size_t i = 0; i < d.size(); ++i)
            if (!(d[i] == '\r' && i + 1 < d.size() && d[i + 1] == '\n'))
                o += d[i];
        return true;
    }
    bool writeAbs(const std::string &path, const std::string &bytes) override
    {
        if (!rawWrite(fs::path(path), bytes))
            return false;
        std::error_code ec;
        auto n = fs::file_size(fs::path(path), ec);
        return !ec && n == bytes.size();
    }
    bool statTail(const std::string &path, long long &size, std::string &tail) override
    {
        ++statTailN;
        std::string d;
        if (!rawRead(fs::path(path), d))
            return false;
        size = (long long)d.size();
        tail = d.size() >= 16 ? d.substr(d.size() - 16) : std::string();
        return true;
    }
    bool svScanStart(uint64_t &seq) override
    {
        if (!svAsync)
        {
            seq = 0;
            return false;
        }
        ++svScanStartN;
        seq = ++svScanSeq;
        return true;
    }
    bool svScanPoll(uint64_t seq, bool &done, SvScanResult &res) override
    {
        ++svScanPollN;
        done = false;
        res = {};
        if (!svAsync || seq == 0 || seq != svScanSeq)
            return false;
        if (!svScanReady)
            return true;
        done = true;
        res = svScanNext;
        return true;
    }
    bool saveInfo(std::string &dir, std::string &st, std::string &plat, std::string &newest) override
    {
        ++saveInfoN;
        if (!savedir)
            return false;
        dir = savedRoot();
        st = stamp ? *stamp : std::string();
        plat = "STEAM";
        newest = "";
        return true;
    }
    std::string saveList() override
    {
        ++saveListN;
        std::string o;
        std::error_code ec;
        fs::path d = root / "saved" / "STEAM" / "SaveGames" / "Data";
        std::vector<std::string> names;
        for (auto &e : fs::directory_iterator(d, ec))
            if (e.is_regular_file() && e.path().extension() == ".sav")
                names.push_back(e.path().stem().string());
        std::sort(names.begin(), names.end());
        for (auto &n : names)
        {
            if (!o.empty())
                o += ",";
            o += n;
        }
        return o;
    }
    std::string dateText() override
    {
        return "DATE";
    }

    std::string sxHostSt = "ok";
    std::vector<int> sxHostArgs;
    std::string sxHost(int k) override
    {
        sxHostArgs.push_back(k);
        stub("sxHost " + std::to_string(k) + (sxHostSt == "ok" ? std::string() : " -> " + sxHostSt));
        if (sxHostSt.rfind("recusado:", 0) == 0)
            return "refused:" + sxHostSt.substr(9);
        if (sxHostSt.rfind("empacotado ", 0) == 0)
            return "packaged " + sxHostSt.substr(11);
        if (sxHostSt == "sem pedido")
            return "idle";
        return sxHostSt;
    }
    bool sxSnap(Id p, const std::string &sids, const std::string &wc, std::string &id, int &n, double &money,
                std::string &hand, bool &reused, std::string &err) override
    {
        stub("sxSnap " + std::to_string(p) + (wc.empty() ? std::string() : " w=" + wc));
        if (!sxSnapOk)
        {
            err = "failed";
            return false;
        }
        id = sxSnapId;
        n = sxSnapN;
        money = sxSnapMoney;
        hand = sxSnapHand;
        reused = sxSnapReused;
        return true;
    }
    std::string sxGet(std::string &id, double &money, std::string &items, std::string &qs, std::string &hand,
                      std::string &w) override
    {
        id = sxId;
        money = sxMoney;
        items = sxItems;
        qs = sxQs;
        hand = sxHand;
        w = sxW;
        return sxState;
    }
    bool sxMark(const std::string &id, const std::string &st) override
    {
        stub("sxMark " + id + " " + st);
        return true;
    }
    bool sxWant(const std::string &id) override
    {
        if (id.size() > 8 && id[0] == '9' && std::find(wants.begin(), wants.end(), id) == wants.end())
            wants.push_back(id);
        stub("sxWant " + id);
        return true;
    }
    bool wpTake(const std::string &, int &k, int &hs, std::string &cid, long long &sz, std::string &err) override
    {
        if (!wpTakeOk)
        {
            err = "unsupported";
            return false;
        }
        k = wpTakeKh;
        hs = wpTakeHs;
        cid = wpTakeCid;
        sz = wpTakeSz;
        return true;
    }
    bool wpLast(std::string &file, std::string &cid, int &k, int &hs) override
    {
        ++wpLastN;
        if (!wpHave)
            return false;
        file = wpFile;
        cid = wpCid;
        k = wpKh;
        hs = wpHs;
        return true;
    }
    bool wpFreezeStart(int, int, const std::string &, uint64_t &seq, std::string &guid, std::string &err) override
    {
        if (!wpAsync)
        {
            err = "unsupported";
            return false;
        }
        seq = ++wpStartSeq;
        guid.clear();
        return true;
    }
    bool wpFreezePoll(uint64_t, bool &done, bool &ok, std::string &guid, std::string &err) override
    {
        ++wpPollN;
        done = wpPollDone;
        ok = wpPollDone && wpPollOk;
        guid = ok ? wpPollGuid : std::string();
        err = (wpPollDone && !wpPollOk) ? std::string("freeze_failed") : std::string();
        return true;
    }
    bool lsholdBusy() override
    {
        return lsholdBusyFlag;
    }
    void lsholdRearm() override
    {
        ++lsholdRearmN;
    }
    void vaultHostLoad(const std::string &) override
    {
        ++vaultLoadN;
    }
    bool wspStart(const std::string &, const std::string &guid, const std::string &file, bool own, bool strip,
                  std::string &) override
    {
        stub("wspStart " + guid + " " + file + (own ? " own" : " hostpos") + (strip ? " strip" : ""));
        wspSt = "run";
        return true;
    }
    std::string wspPoll(std::string &d) override
    {
        d = wspD;
        return wspSt;
    }
    void wspCancel() override
    {
        ++wspCancelN;
        if (wspSt == "run")
            wspSt = "none";
    }
    std::string sxIn(const std::string &id, std::string &d) override
    {
        d = sxInD;
        return sxInSt;
    }
    bool sxInstall(const std::string &id, std::string &g, int &k, std::string &cid, std::string &err) override
    {
        stub("sxInstall " + id);
        if (!sxInstOk)
        {
            err = "refused";
            return false;
        }
        g = sxInstG;
        k = sxInstKh;
        cid = sxInstCid;
        return true;
    }
    bool sxUndo(const std::string &g) override
    {
        stub("sxUndo " + g);
        return true;
    }

    Id localPawn() override
    {
        return pw;
    }
    bool pawnAlive(Id p) override
    {
        return p != 0 && alive;
    }
    bool hp(Id, double &o) override
    {
        o = 100;
        return true;
    }
    bool movementMode(Id, int &o) override
    {
        o = mm;
        return true;
    }
    bool setMovementMode(Id, int m) override
    {
        stub("setMovementMode " + std::to_string(m));
        mm = m;
        return true;
    }
    bool location(Id, V3 &o) override
    {
        o = lpos;
        return true;
    }
    bool localPos(V3 &o) override
    {
        o = lpos;
        return pw != 0;
    }
    bool money(Id, double &o) override
    {
        o = cash;
        return true;
    }
    bool modifyMoney(Id, long long d) override
    {
        stub("modifyMoney " + std::to_string(d));
        cash += (double)d;
        return true;
    }
    bool itemCount(Id, const std::string &sid, int &o) override
    {
        auto it = inv.find(sid);
        o = it == inv.end() ? 0 : it->second;
        return true;
    }
    bool ammoLoaded(Id, const std::string &sid, int &o) override
    {
        auto it = loaded.find(sid);
        o = it == loaded.end() ? 0 : it->second;
        return true;
    }
    bool createItem(const std::string &sid, int n, std::string &err) override
    {
        stub("createItem " + sid + " " + std::to_string(n));
        if (!createOk)
        {
            err = "failed";
            return false;
        }
        inv[sid] += n;
        return true;
    }
    bool forcedAutoSave(std::string &err) override
    {
        stub("forcedAutoSave");
        if (!saveOk)
        {
            err = "failed";
            return false;
        }
        return true;
    }
    bool joinAutoSave(std::string &err) override
    {
        stub("joinAutoSave");
        if (!saveOk)
        {
            err = "CanSaveNow(Auto) asked 1, allowed 0";
            return false;
        }
        return true;
    }
    bool loadLastSave(std::string &err) override
    {
        ++loadLastSaveN;
        stub("loadLastSave");
        if (!loadOk)
        {
            err = "falhou";
            return false;
        }
        return true;
    }
    int loadBegins(std::string &guid) override
    {
        guid = loadGuid;
        return loadN;
    }
    bool part(const char *tag, std::string &o) override
    {
        auto it = parts.find(tag);
        if (it == parts.end())
            return false;
        o = it->second;
        return true;
    }
    int peerState() override
    {
        return pst;
    }
    bool peerLiveFalse() override
    {
        return !plive;
    }
    int peerSessions() override
    {
        return psess;
    }
    bool remotePos(V3 &o) override
    {
        if (!hasR)
            return false;
        o = rpos;
        return true;
    }

    QuestResult questApply(const std::string &kind, const std::optional<std::string> &a,
                           const std::optional<std::string> &b, const std::optional<std::string> &c,
                           const std::optional<std::string> &sid, bool live) override
    {
        auto s = [](const std::optional<std::string> &v) { return v ? *v : std::string("nil"); };
        stub("quest " + kind + " " + s(a) + " " + s(b) + " " + s(c) + " " + s(sid) + " " + (live ? "true" : "nil"));
        QuestResult r;
        r.ok = true;
        r.r = 1;
        return r;
    }
    void rbDone(const std::string &why) override
    {
        stub("rbDone " + why);
        qs().rbWait.reset();
    }
    int hostLogSize() override
    {
        return kh;
    }
    std::optional<long long> hostGen() override
    {
        return gen;
    }
    void qiReset() override
    {
        stub("qiReset");
    }
    bool questTableOn() override
    {
        return qtab.has_value();
    }
    bool isQuestItem(const std::string &sid) override
    {
        return qtab && qtab->count(sid);
    }
    void itemRemove(const std::string &sid, int n) override
    {
        stub("itemRemove " + sid + " " + std::to_string(n));
        auto lf = loaded.find(sid);
        int lo = lf == loaded.end() ? 0 : lf->second;
        inv[sid] -= std::min(n, std::max(0, inv[sid] - lo));
        if (inv[sid] <= 0)
            inv.erase(sid);
    }
    bool itemsBusy() override
    {
        return busy;
    }
    int questsHeld() override
    {
        return held;
    }
    bool cineFrozen() override
    {
        return frozen;
    }
    bool cineJoinBusy() override
    {
        return frozen || rcine;
    }
    bool downed() override
    {
        return down;
    }
    bool emNoSave() override
    {
        return emns;
    }
    void emSaveEnd(const char *) override
    {
        ++emSaveEndN;
    }
    bool lsHostUp() const override
    {
        return hostUp;
    }
    bool vaultHostMetaReady(const std::string &) override
    {
        ++metaProbeN;
        return metaReady;
    }
    void leashSet(const std::string &name, double m, double secs, const std::string &why, bool hard) override
    {
        stub("lrSet " + name + " " + why);
    }
    void leashDrop(const std::string &name, const std::string &why) override
    {
        if (name == "join_park")
            ++joinParkDropN;
        stub("lrDrop " + name + " " + why);
    }
    bool leashPull(const std::string &name, double m, double secs, const std::string &why) override
    {
        stub("lrPull " + name + " " + why);
        return pullOk;
    }
};

static std::string rest(std::istringstream &is)
{
    std::string r;
    std::getline(is, r);
    if (!r.empty() && r[0] == ' ')
        r.erase(0, 1);
    return r;
}

// Quest event log helpers for the #EV rollback tests: live events E1..En, and a rolled-back log whose first kh events
// survive the save and whose rest is a new timeline.
static std::vector<std::string> ev_live(uint64_t n)
{
    std::vector<std::string> out;
    for (uint64_t q = 1; q <= n; ++q)
        out.push_back("E" + std::to_string(q));
    return out;
}

static std::vector<std::string> ev_rolled(const std::vector<std::string> &live, uint64_t kh, uint64_t newLen)
{
    std::vector<std::string> out(live.begin(), live.begin() + static_cast<std::ptrdiff_t>(kh));
    for (uint64_t q = kh + 1; q <= newLen; ++q)
        out.push_back("R" + std::to_string(q));
    return out;
}

static std::vector<uint64_t> ev_seqs(uint64_t from, uint64_t to)
{
    std::vector<uint64_t> out;
    for (uint64_t q = from; q <= to; ++q)
        out.push_back(q);
    return out;
}

// One host-to-client round trip on view 0: the batch, the client's ingest and drain up to stopAt, then its ack back.
static void ev_round(s2m_evstream::Host &h, s2m_evstream::Client &c, uint64_t stopAt, std::vector<uint64_t> &got)
{
    uint64_t skh = 0;
    const std::string batch = h.emit(0);
    if (!batch.empty())
        c.ingest(batch, skh);
    c.drain(
        [&](uint64_t sq, const std::string &, bool) {
            if (sq > stopAt)
                return false;
            got.push_back(sq);
            return true;
        },
        64);
    const std::string ea = c.ack();
    h.on_ack(0, std::string_view(ea).substr(4));
}

static void ev_run(s2m_evstream::Host &h, s2m_evstream::Client &c, uint64_t stopAt, std::vector<uint64_t> &got)
{
    for (int r = 0; r < 400; ++r)
        ev_round(h, c, stopAt, got);
}

static int runUnitTests()
{
    int fails = 0;
    auto chk = [&](bool ok, const char *what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        std::fflush(stdout);
        if (!ok)
            ++fails;
    };
    const fs::path base = fs::temp_directory_path() / "s2m_save_unit_w14_w35";
    std::error_code ec;
    fs::remove_all(base, ec);

    auto makeWorld = [&](const std::string &sub, std::ostringstream &sink) -> World {
        World w;
        w.root = base / sub;
        w.out = &sink;
        fs::create_directories(w.root / "B");
        fs::create_directories(w.root / "saved" / "STEAM" / "SaveGames" / "Data");
        w.host = false;
        w.flags["csave"] = 1;
        w.flags["n7"] = 1;
        w.flags["n7sv"] = 1;
        w.flags["n7eq"] = 0;
        w.flags["qsync"] = 1;
        w.flags["qrollback"] = 1;
        w.flags["joinport"] = 0;
        w.flags["kit"] = 0;
        w.flags["sxjoin"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["wsplice"] = 1;
        w.flags["hostinvsave"] = 0;
        w.t = 1.0;
        w.pw = 1000;
        w.pst = 1;
        w.psess = 1;
        w.plive = true;
        return w;
    };

    const std::string G1 = "11111111111111111111111111111111";
    const std::string G2 = "22222222222222222222222222222222";
    const std::string CID = "c6ad219ea28b4";

    // 1. wspCancel on 120 s timeout
    {
        std::ostringstream sink;
        World w = makeWorld("t1_timeout", sink);
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100();
        w.t = 3.0;
        w.parts["B"] = "5,3," + CID + ",0,1,3,abc";
        tick100();
        for (int i = 0; i < 20; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        w.stamp = "STEAM=2:2;NULL=-";
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "DDDDDDDDDDDDDDDDDDDDDDDDDDDD-one-saved");
        for (int i = 0; i < 8; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        w.wpHave = true;
        w.wpCid = CID;
        w.wpKh = 3;
        w.wpHs = 1;
        w.wpFile = CID + "__" + (w.wants.empty() ? std::string("none") : w.wants[0]) + ".pkg";
        tick100();
        chk(w.wspSt == "run" && w.wspCancelN == 0, "wsp timeout: splice started");
        w.t += 121.0;
        tick100();
        chk(w.wspCancelN == 1 && w.wspSt == "none", "wsp timeout: wspCancel called after 120s");
    }

    // 2. wspCancel in svPre + Row::wp persisted in svSave and copied in svPair
    {
        std::ostringstream sink;
        World w = makeWorld("t2_svpre_wp", sink);
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G2 + ".sav"), "BBBBBBBBBBBBBBBBBBBBBBBB-two");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100();
        // Host save #1 (kh=3) -> client records G1 with wp=wants[0]
        w.t = 3.0;
        w.parts["B"] = "5,3," + CID + ",0,1,3,abc";
        tick100();
        for (int i = 0; i < 20; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        w.stamp = "STEAM=2:2;NULL=-";
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "DDDDDDDDDDDDDDDDDDDDDDDDDDDD-one-saved");
        for (int i = 0; i < 8; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        std::string pares1;
        rawRead(w.root / "B" / "n7sv_pares.txt", pares1);
        std::string req1 = w.wants.size() >= 1 ? w.wants[0] : "";
        chk(!req1.empty() && pares1.find("\t" + req1) != std::string::npos, "svSave persists column 8 Row::wp");
        // Host save #2 (kh=5) -> client records G2 with wp=wants[1]
        w.parts["B"] = "5,5," + CID + ",0,2,5,abc";
        tick100();
        for (int i = 0; i < 2; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        w.stamp = "STEAM=3:3;NULL=-";
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G2 + ".sav"), "EEEEEEEEEEEEEEEEEEEEEEEEEEEE-two-saved");
        for (int i = 0; i < 8; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        std::string req2 = w.wants.size() >= 2 ? w.wants[1] : "";
        // Start wsp on G2
        w.wpHave = true;
        w.wpCid = CID;
        w.wpKh = 5;
        w.wpHs = 2;
        w.wpFile = CID + "__" + req2 + ".pkg";
        tick100();
        chk(w.wspSt == "run" && w.wspCancelN == 0, "svPre: splice running on G2 before rollback");
        // Host rolls back to kh=3 (hl=1, gen=6)
        w.parts["B"] = "6,3," + CID + ",1,2,3,abc";
        w.t += 1.0;
        tick100();
        chk(w.wspCancelN >= 1, "svPre: wspCancel called before svPair/loadLastSave");
        std::string pares2;
        rawRead(w.root / "B" / "n7sv_pares.txt", pares2);
        // G2 row should now carry req1 (copied from pick=G1)
        bool g2HasReq1 = pares2.find(G2 + "\t3\t") != std::string::npos &&
                         pares2.find("\t" + req1) != std::string::npos && pares2.find("\t" + req2) == std::string::npos;
        chk(g2HasReq1, "svPair copies r.wp = pick->wp and persists it");
    }

    // 3. svLoad backward compatibility (7-col & 8-col) restores Row::wp across restart
    {
        std::ostringstream sink;
        World w = makeWorld("t3_svload_wp", sink);
        std::string sav1 = "AAAAAAAAAAAAAAAAAAAAAAAA-one-16bytes";
        std::string sav2 = "BBBBBBBBBBBBBBBBBBBBBBBB-two-16bytes";
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), sav1);
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G2 + ".sav"), sav2);
        auto sigOf = [](const std::string &d) {
            std::string tail = d.substr(d.size() - 16);
            long long h = 0;
            for (unsigned char c : tail)
                h = (h * 31 + c) % 2147483647LL;
            return std::to_string(d.size()) + ":" + std::to_string(h);
        };
        std::string s1 = sigOf(sav1), s2 = sigOf(sav2);
        std::string pares = "#N7SV 1\nR\t1\t" + G1 + "\t3\t" + s1 + "\t" + CID + "\t" + CID +
                            "\n"
                            "R\t2\t" +
                            G2 + "\t3\t" + s2 + "\t" + CID + "\t" + CID +
                            "\t91760000000001\n"
                            "B\t" +
                            G1 + "\t" + s1 + "\nB\t" + G2 + "\t" + s2 + "\nD\t0\n";
        rawWrite(w.root / "B" / "n7sv_pares.txt", pares);
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        w.parts["B"] = "5,3," + CID + ",0,1,3,abc";
        w.wpHave = true;
        w.wpCid = CID;
        w.wpKh = 3;
        w.wpHs = 1;
        w.wpFile = CID + "__91760000000001.pkg";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // session init
        w.t += 1.0;
        tick100(); // wspTick sees loaded 8-col Row::wp == 91760000000001
        chk(w.wspSt == "run" && sink.str().find("wspStart " + G2) != std::string::npos,
            "svLoad restores column 8 Row::wp and stays backward-compat with 7-col rows");
    }

    // 4. W3.5 Part 1: wspTick 1.0s idle throttle, unchanged-file svDir skip, and immediate wakeup on wpTake/svRec
    {
        std::ostringstream sink;
        World w = makeWorld("t4_wsp_throttle", sink);
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100();
        // Record G1 and complete splice
        w.t = 3.0;
        w.parts["B"] = "5,3," + CID + ",0,1,3,abc";
        tick100();
        for (int i = 0; i < 20; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        w.stamp = "STEAM=2:2;NULL=-";
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "DDDDDDDDDDDDDDDDDDDDDDDDDDDD-one-saved");
        for (int i = 0; i < 8; ++i)
        {
            tick100();
            w.t += 1.0;
        }
        w.wpHave = true;
        w.wpCid = CID;
        w.wpKh = 3;
        w.wpHs = 1;
        w.wpFile = CID + "__" + w.wants[0] + ".pkg";
        tick100();
        w.wspSt = "done";
        w.wspD = "ok";
        w.t += 1.0;
        tick100(); // completes splice
        w.t += 1.0;
        tick100(); // caches wspCheckedFile = file
        // Now measure 20 idle ticks at 0.1s (2.0s total)
        w.wpLastN = 0;
        w.saveInfoN = 0;
        for (int i = 0; i < 20; ++i)
        {
            w.t += 0.1;
            tick100();
        }
        chk(w.wpLastN <= 3, "wspTick idle throttled to ~1 Hz (<=3 wpLast calls in 20 ticks)");
        chk(w.saveInfoN == 0, "wspTick short-circuits unchanged file before calling svDir/saveInfo");

        // Immediate wakeup on wpTake within 0.1s (< 1.0s throttle)
        w.saveOk = false; // keep Q.csWait idle so wspTick isn't paused waiting for autosave
        w.t += 0.1;
        w.parts["B"] = "5,3," + CID + ",0,2,3,abc";
        tick100(); // wpAsk creates REQ2
        w.sxInSt = "ready";
        w.wpTakeOk = true;
        w.wpTakeKh = 3;
        w.wpTakeHs = 2;
        w.wpTakeCid = CID;
        w.wpFile = CID + "__" + w.wants[1] + ".pkg";
        int wpBefore = w.wpLastN;
        w.t += 0.1; // well within 1.0s throttle!
        tick100();  // wpTick calls wpTake -> wakes wspTick immediately on same tick!
        chk(w.wpLastN == wpBefore + 1, "wpTake wakes wspTick immediately within 1.0s throttle");

        // Immediate wakeup on svRec within 0.1s (< 1.0s throttle)
        w.saveOk = true;
        w.t += 0.1;
        tick100(); // starts forcedAutoSave (Q.csWait active)
        w.stamp = "STEAM=3:3;NULL=-";
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G2 + ".sav"), "EEEEEEEEEEEEEEEEEEEEEEEEEEEE-two-saved");
        w.t += 0.1;
        tick100();  // detects stamp change (sets W.okAt)
        w.t += 5.0; // confirm delay passes (csconfirm=5)
        w.wspSt = "none";
        tick100(); // csTick -> record -> svRec -> wakes wspTick immediately on same tick!
        chk(w.wspSt == "run", "svRec wakes wspTick immediately on same tick to start splice");
    }

    // 5. roleChanged() releases emSaveEnd + leashDrop("join_park"), cancels wsp, bumps wpGen, preserves EQ
    {
        std::ostringstream sink;
        World w = makeWorld("t5_role_changed", sink);
        w.flags["n7eq"] = 1;
        w.flags["n7sv"] = 0;
        w.flags["n7keeploot"] = 1;
        w.flags["leashown"] = 1;
        w.flags["hostinvsave"] = 0;
        rawWrite(w.root / "B" / "s2u_equip.tsv", "GunPM\tw\tA918\t8\n");
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({"GunPM", "A918"});
        // Load EQ table once via client n7Follow -> n7Stage(load -> settle -> n7Diff -> n7EqTab)
        w.inv["GunPM"] = 1;
        w.t = 1.0;
        tick100(); // init sess
        w.t = 2.0;
        tick100(); // init cid/hl=0
        n7DieFollow();
        w.t = 3.0;
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc"; // hl=1 triggers n7Follow
        tick100();
        w.pw = 200; // new pawn loaded
        w.inv.erase("GunPM");
        qs().rbWait.reset();
        w.t = 4.0;
        tick100();  // load -> settle
        w.t = 30.0; // past n7settle -> runs n7Diff -> loads EQ
        tick100();
        int eqBefore = w.eqReads;
        chk(eqBefore == 1, "roleChanged setup: s2u_equip.tsv loaded once");

        // Arm csWait with emHeld=true and join_park leash
        qs().csWait.emplace();
        qs().csWait->at = w.t;
        qs().csWait->emHeld = true;
        w.pst = 2; // silent -> joinTick sets join_park
        w.joinParkDropN = 0;
        w.emSaveEndN = 0;
        joinTick();
        roleChanged();
        chk(w.emSaveEndN == 1, "roleChanged: releases emSaveEnd when csWait->emHeld was true");
        chk(w.joinParkDropN >= 1, "roleChanged: calls leashDrop(\"join_park\")");
        chk(!qs().csWait.has_value(), "roleChanged: clears QState::csWait");

        // Verify EQ table was preserved (re-running n7Diff does NOT re-read s2u_equip.tsv)
        w.pst = 1;
        w.pw = 300;
        w.inv["GunPM"] = 1;
        w.t += 1.0;
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        tick100();
        w.t += 1.0;
        tick100();
        n7DieFollow();
        w.t += 2.0;
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        tick100();
        w.pw = 400;
        w.inv.erase("GunPM");
        qs().rbWait.reset();
        w.t += 1.0;
        tick100();
        w.t += 30.0;
        tick100();
        chk(w.eqReads == eqBefore, "roleChanged: preserves EQ table without re-reading s2u_equip.tsv");

        // Verify host async wpFreeze job is dropped & wpGen bumped on roleChanged()
        w.host = true;
        w.wpAsync = true;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["sxjoin"] = 1;
        w.pw = 500;
        w.kh = 3;
        roleChanged();
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        w.t += 1.0;
        tick100(); // arms N.pend
        w.t += 12.0;
        tick100(); // starts async wpFreezeStart (seq=1)
        chk(w.wpStartSeq == 1, "roleChanged setup: host async wpFreezeStart enqueued");
        w.wpPollN = 0;
        roleChanged(); // clears wpJobs + bumps wpGen
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        w.t += 1.0;
        tick100(); // fresh host session must not poll stale seq=1
        chk(w.wpPollN == 0 && w.vaultLoadN == 0, "roleChanged: drops stale host wpJobs and bumps wpGen");

        // Verify locked English JoinHostStatus prefix ("refused:") triggers host joinAutoSave directly
        w.flags["hostinvsave"] = 0;
        w.flags["sxhsave"] = 1;
        w.sxHostSt = "refused: host must save";
        w.pw = 600;
        roleChanged();
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        w.t += 1.0;
        tick100(); // arms N.pend
        w.t += 12.0;
        tick100(); // resolves N.pend -> sets N.sxLd = true
        w.t += 1.0;
        tick100(); // sees "refused: host must save" -> triggers joinAutoSave
        chk(sink.str().find("STUB joinAutoSave") != std::string::npos,
            "JoinHostStatus: English 'refused:' prefix triggers host joinAutoSave");
    }

    // Async svScan (P3: non-blocking save/saveIn background directory scan + drift detection)
    {
        fs::path root = base / "async_svscan";
        fs::create_directories(root / "B");
        fs::create_directories(root / "saved" / "STEAM" / "SaveGames" / "Data");
        World w;
        w.root = root;
        std::ostringstream sink;
        w.out = &sink;
        w.host = false;
        w.svAsync = true;
        w.svScanReady = false;
        w.flags["n7"] = 1;
        w.flags["qsync"] = 1;
        w.flags["n7sv"] = 1;
        w.flags["csave"] = 1;
        w.flags["hostinvsave"] = 1;
        w.flags["joinport"] = 0;
        w.pst = 1;
        w.psess = 1;
        w.pw = 700;
        w.t = 10.0;
        const std::string AG1 = "11111111111111111111111111111111";
        w.svScanNext.ok = true;
        w.svScanNext.names = {AG1};
        w.svScanNext.sigs = {{AG1, "100:111"}};

        reset();
        bind(&w);
        setLootSids({});

        tick100(); // svTick starts async scan seq=1 without blocking on saveList/statTail
        chk(w.svScanStartN == 1 && w.saveListN == 0 && w.statTailN == 0,
            "async svScan: svTick starts background scan with zero sync disk I/O");

        w.t += 0.1;
        tick100(); // still in progress -> polls only, no second start
        chk(w.svScanStartN == 1 && w.svScanPollN == 1 && w.saveListN == 0 && w.statTailN == 0,
            "async svScan: in-flight poll does zero sync disk I/O");

        w.svScanReady = true;
        w.t += 0.1;
        tick100(); // completes baseline scan
        std::string pares;
        chk(rawRead(root / "B" / "n7sv_pares.txt", pares) && pares.find(AG1) != std::string::npos,
            "async svScan: completed baseline scan writes n7sv_pares.txt");

        // Advance 11s -> next drift scan detects changed signature asynchronously
        w.svScanReady = false;
        w.svScanNext.sigs[AG1] = "100:222";
        w.t += 11.0;
        tick100();
        chk(w.svScanStartN == 2 && w.saveListN == 0 && w.statTailN == 0,
            "async svScan: 10s cadence starts second background scan");
        w.svScanReady = true;
        w.t += 0.1;
        tick100();
        chk(sink.str().find("save.pair_drift changed=1") != std::string::npos && w.saveListN == 0 && w.statTailN == 0,
            "async svScan: detects save drift from background scan with zero sync I/O");

        // roleChanged cancels pending async scan cleanly
        w.svScanReady = false;
        w.t += 11.0;
        tick100();
        chk(w.svScanStartN == 3, "async svScan: third scan started before roleChanged");
        int pollsBefore = w.svScanPollN;
        roleChanged();
        w.host = true;
        w.t += 0.1;
        tick100();
        chk(w.svScanPollN == pollsBefore, "async svScan: roleChanged clears pending scanSeq");
    }

    // A2 #11: leaveWait() polls V.recPend via svPollPendingRec() even when svTick() gates (n7/qsync/csave) are off
    {
        std::ostringstream sink;
        World w = makeWorld("t6_leavewait_recpend", sink);
        w.svAsync = true;
        w.svScanReady = true;
        w.flags["n7"] = 1;
        w.flags["qsync"] = 1;
        w.flags["n7sv"] = 1;
        w.flags["csave"] = 1;
        w.flags["joinport"] = 0;
        w.flags["clqwait"] = 12;
        w.flags["csconfirm"] = 5;
        w.stamp = "STEAM=1:1;NULL=-";
        w.svScanNext.ok = true;
        w.svScanNext.names = {G1};
        w.svScanNext.sigs = {{G1, "100:111"}};
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";

        reset();
        bind(&w);
        setLootSids({});

        // Initialize session, N.cid, and baseline svScan
        tick100();
        w.t += 0.1;
        tick100();

        // Start leave save -> arms Q.csWait and Q.lvOn
        std::string why;
        int rc = leaveAsk(why);
        chk(rc == 1 && qs().lvOn && qs().csWait.has_value(), "A2-#11a: leaveAsk arms Q.csWait and Q.lvOn");

        // Save completes on disk and triggers async svRec() -> arms V.recPend
        w.svScanReady = false;
        w.svScanNext.names = {G1, G2};
        w.svScanNext.sigs = {{G1, "100:111"}, {G2, "200:222"}};
        w.stamp = "STEAM=2:2;NULL=-";
        w.t += 0.2;
        tick100(); // sees stamp change (sets W.okAt)
        w.t += 5.1;
        tick100(); // confirms csave -> calls svRec() -> V.recPend armed (not ready yet)
        chk(!qs().csWait.has_value() && qs().lvOn, "A2-#11b: Q.csWait finished while V.recPend keeps leaveWait active");

        // Turn OFF all svTick() gates (n7, qsync, csave)
        w.flags["n7"] = 0;
        w.flags["qsync"] = 0;
        w.flags["csave"] = 0;
        w.t += 0.2;
        tick100(); // svTick() does NOT run while gates are off
        chk(leaveWait(), "A2-#11c: leaveWait still waits while async svRec scan is in flight");

        // Async scan completes -> leaveWait() must finish immediately via svPollPendingRec() (well before 12 s clqwait)
        w.svScanReady = true;
        w.t += 0.2;
        tick100();
        bool stillWaiting = leaveWait();
        std::string pares;
        rawRead(w.root / "B" / "n7sv_pares.txt", pares);
        chk(!stillWaiting && !qs().lvOn,
            "A2-#11d: leaveWait completes promptly via svPollPendingRec even with n7/qsync/csave off");
        chk(sink.str().find("save.leave act=done ok=1") != std::string::npos &&
                sink.str().find("why=timeout") == std::string::npos,
            "A2-#11e: leaveWait logs ok=1 without hitting 12 s clqwait timeout");
        chk(pares.find(G2) != std::string::npos, "A2-#11f: svPollPendingRec finished recording G2 into n7sv_pares.txt");
    }

    // 7. n7Early() under hostinvsave=1 triggers hostinvFollow("host_load_early") immediately,
    // prevents premature n7Follow qdiv, and avoids duplicate reload when hl > N.hl arrives
    {
        std::ostringstream sink;
        World w = makeWorld("t7_hostinv_hld_immediate", sink);
        w.flags["hostinvsave"] = 1;
        w.flags["n7early"] = 1;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        w.parts["HLD"] = "1,3," + G1;
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // init session (hl=1, g=5)
        w.t += 1.0;
        tick100(); // baseline hldSeen=1
        // Host begins reload -> HLD seq increments to 2 -> immediately triggers hostinvFollow("host_load_early")
        w.t += 1.0;
        w.parts["HLD"] = "2,3," + G2;
        tick100();
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.early act=follow why=hostinvsave save=") != std::string::npos &&
                sink.str().find("save.host_load act=lshold_rearm ok=1 why=host_load_early") != std::string::npos,
            "R6-13.1a: n7Early under hostinvsave=1 fires hostinvFollow immediately on HLD");

        // Premature qdiv triggers n7Follow() while early load is in flight -> must defer, NEVER lock N.stage="load"
        w.t += 1.0;
        n7Follow();
        chk(n7Idle() && w.loadLastSaveN == 1 && w.lsholdRearmN == 1 &&
                sink.str().find("save.follow act=defer why=hostinvsave_hld_pending") != std::string::npos,
            "R6-13.1b: n7Follow defers while early HLD load is pending and keeps N.stage idle");

        // Host double-loads (HLD seq=3) while Client is parked in lsholdBusy -> rearms N.early without calling
        // loadLastSave again
        w.lsholdBusyFlag = true;
        w.t += 1.0;
        w.parts["HLD"] = "3,4," + G1;
        tick100();
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.early act=rearm why=hostinvsave_in_flight") != std::string::npos,
            "R6-13.1c: Host double-load while lsholdBusy rearms early state without duplicate loadLastSave");

        // Subsequent hl > N.hl arrives (matching seq=3 kh=4, even with SAME gen g=5) -> must NOT trigger a second
        // reload!
        w.t += 5.0;
        w.parts["B"] = "5,4," + CID + ",2,0,4,abc";
        tick100();
        w.lsholdBusyFlag = false;
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.early act=matched hl=2 kh=4") != std::string::npos,
            "R6-13.1d: hl > N.hl after early HLD load matches without triggering a second reload");
    }

    // 8. n7Follow() with no HLD pending under hostinvsave=1 runs lsholdRearm + loadLastSave (not
    // legacy svPair)
    {
        std::ostringstream sink;
        World w = makeWorld("t8_hostinv_qdiv_follow", sink);
        w.flags["hostinvsave"] = 1;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // init session
        w.t += 1.0;
        n7Follow();
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 && n7Idle() &&
                sink.str().find("save.host_load act=lshold_rearm ok=1 why=qdiv") != std::string::npos &&
                sink.str().find("save.follow ok=") == std::string::npos,
            "R5-2b.3: n7Follow without HLD pending uses hostinvFollow (lsholdRearm + loadLastSave), not legacy svPair");
    }

    // 9. Empty Client\Data\ guard triggers pre_autosave, then reloads once save appears
    {
        std::ostringstream sink;
        World w = makeWorld("t9_hostinv_empty_dir", sink);
        w.flags["hostinvsave"] = 1;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        // Intentionally NO .sav file in saved/STEAM/SaveGames/Data!
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // init session (hl=1)
        w.t += 1.0;
        w.parts["B"] = "5,3," + CID + ",2,0,3,abc"; // hl=2
        tick100();
        chk(w.loadLastSaveN == 0 && w.lsholdRearmN == 0 &&
                sink.str().find("save.host_load act=pre_autosave ok=1 why=host_load") != std::string::npos &&
                sink.str().find("STUB forcedAutoSave") != std::string::npos,
            "R5-2b.empty_a: empty Client/Data triggers pre_autosave before loadLastSave");
        // Now the autosave lands on disk -> next tick fires lsholdRearm + loadLastSave
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-autosave");
        w.t += 2.0;
        tick100();
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.host_load act=lshold_rearm ok=1 why=host_load hl=2") != std::string::npos,
            "R5-2b.empty_b: once local save appears on disk, pending hostinvFollow fires lsholdRearm + loadLastSave");
    }

    // 10. Host reload under hostinvsave=1 with async wpFreezeStart does NOT bump hl until wpFreezePoll
    // completes
    {
        std::ostringstream sink;
        World w = makeWorld("t10_r1_defer_hl", sink);
        w.host = true;
        w.wpAsync = true;
        w.wpPollDone = false;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["sxjoin"] = 1;
        w.pw = 100;
        w.kh = 3;
        w.gen = 10;
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // first pawn arms N.pend
        w.t += 12.0;
        tick100(); // host_ready (first=true -> starts async freeze #1, hl stays 0)
        w.wpPollDone = true;
        w.t += 1.0;
        tick100(); // finishes initial freeze
        std::string b0 = n7B();
        chk(b0.find(",0,0,3,") == 0, "R5-R1a: initial host_ready keeps hl=0");

        // Now Host reloads (pawn changes 100 -> 200) while async freeze is pending
        w.wpPollDone = false;
        w.vaultLoadN = 0;
        w.pw = 200;
        w.t += 1.0;
        tick100(); // detects pawn change, arms N.pend
        w.t += 12.0;
        tick100(); // settles -> starts async wpFreezeStart with bumpHl=true; hl MUST NOT bump yet!
        std::string bMid = n7B();
        chk(bMid.find(",0,0,3,") == 0 && w.vaultLoadN == 0 &&
                sink.str().find("save.host_load hl=1") == std::string::npos,
            "R5-R1b: hl stays 0 while async wpFreezeStart is still in flight");

        // Async freeze finishes -> vaultHostLoad runs, THEN hl bumps to 1!
        w.wpPollDone = true;
        // The directory stamp advances while the load is still in flight: the loaded save is older than an
        // autosave sitting next to it, so this is a pre-existing .sav, not a save created after the load.
        w.stamp = "STEAM=9:9;NULL=-";
        w.t += 1.0;
        tick100();
        std::string bDone = n7B();
        chk(bDone.find(",1,0,3,") == 0 && w.vaultLoadN == 1 &&
                sink.str().find("save.host_load hl=1 gen=10 kh=3") != std::string::npos,
            "R5-R1c: hl bumps to 1 and vaultHostLoad fires once wpFreezePoll completes");

        // The load baselines the save watcher, so the pre-existing stamp is never mistaken for a new save.
        w.t += 8.0;
        tick100();
        w.t += 6.0;
        tick100();
        chk(n7B().find(",1,0,") == 0 && sink.str().find("save.host_save hs=") == std::string::npos,
            "R5-R1d: a pre-load .sav stamp is baselined away, so no stale host_save is detected");
    }

    // 10b. A reload whose save carries a usable NolaMeta envelope starts the vault load as soon as the new pawn
    // appears, so the save transfer is not held for the quest rollback check; that check still gates the settle
    // (hl bump) and no second load runs. Without an envelope the load keeps waiting for the settle.
    for (const bool metaReady : {true, false})
    {
        std::ostringstream sink;
        World w = makeWorld(metaReady ? "t10b_early_meta_load" : "t10b_no_meta_waits", sink);
        w.host = true;
        w.wpAsync = true;
        w.wpPollDone = true;
        w.metaReady = metaReady;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["sxjoin"] = 1;
        w.flags["csave"] = 1;
        w.flags["qrollback"] = 1;
        w.pw = 100;
        w.kh = 3;
        w.gen = 10;
        w.loadN = 1;
        w.loadGuid = G1;
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // first pawn arms N.pend
        w.t += 12.0;
        tick100(); // first settle
        w.t += 1.0;
        tick100();
        w.vaultLoadN = 0;

        // The host reloads: new pawn, rollback check still pending.
        qs().rbCheckPending = true;
        w.pw = 200;
        w.loadN = 2;
        w.t += 1.0;
        tick100();
        w.t += 0.2;
        tick100();
        chk(w.vaultLoadN == (metaReady ? 1 : 0),
            metaReady ? "10b: vault load runs right after the new pawn appears, not after the settle"
                      : "10b: without a usable envelope the vault load still waits for the settle");
        if (!metaReady)
            chk(w.metaProbeN == 1, "10b: a failed envelope probe is not repeated on the next save tick");
        if (metaReady)
        {
            w.sxHostArgs.clear();
            w.t += 0.5;
            tick100();
            chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() >= 0,
                "10b: the save transfer is open before the settle (not held at -1)");
        }
        // Past the 11 s settle window with the rollback check still pending: no hl bump, no second load.
        w.t += 12.0;
        tick100();
        chk(n7B().find(",0,0,") == 0 && w.vaultLoadN == (metaReady ? 1 : 0),
            "10b: the settle still waits while the rollback check is pending");
        qs().rbCheckPending = false;
        w.t += 1.0;
        tick100();
        w.t += 1.0;
        tick100();
        chk(n7B().find(",1,0,") == 0 && w.vaultLoadN == 1,
            "10b: once the check clears the settle bumps hl and the load has run exactly once");
    }

    // 11. leaveAsk returns 0 ("pawn dead: no save") when pawnAlive(pw) is false
    {
        std::ostringstream sink;
        World w = makeWorld("t11_c5_pawn_dead", sink);
        w.flags["clqsave"] = 1;
        w.alive = false;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100();
        std::string why;
        int rc = leaveAsk(why);
        chk(rc == 0 && why == "pawn dead: no save" && !qs().lvOn && !qs().csWait.has_value(),
            "R5-C5: leaveAsk returns 0 ('pawn dead: no save') when pawnAlive is false");
    }

    // 12. n7Boot under hostinvsave=1 bootstraps when R.n==0 && !R.wc && kh>0
    {
        std::ostringstream sink;
        World w = makeWorld("t12_hostinv_boot_bootstrap", sink);
        w.flags["hostinvsave"] = 1;
        // No client_applied.txt (or empty -> R.n == 0, !R.wc), local save present on disk, Host has kh=5
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,5," + CID + ",0,0,5,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // init session -> n7Boot sees R.n==0 && !R.wc && kh==5 -> bootstrap!
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.boot act=hostinvsave_bootstrap cli_n=0 kh=5") != std::string::npos &&
                sink.str().find("save.host_load act=lshold_rearm ok=1 why=boot_no_lshold") != std::string::npos,
            "R5-2b.boot: n7Boot bootstraps client via hostinvFollow when R.n==0 && !R.wc && kh>0");
    }

    // 13. Counterfactual audit #9: hostinvFollow skips doomed pre_autosave when pawn is dead and loads immediately
    {
        std::ostringstream sink;
        World w = makeWorld("t13_hostinv_dead_skip_autosave", sink);
        w.flags["hostinvsave"] = 1;
        w.alive = false;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        // Intentionally NO .sav file in saved/STEAM/SaveGames/Data!
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // init session (hl=1)
        w.t += 1.0;
        w.parts["B"] = "5,3," + CID + ",2,0,3,abc"; // hl=2
        tick100();
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.host_load act=skip_pre_autosave why=pawn_dead") != std::string::npos &&
                sink.str().find("STUB forcedAutoSave") == std::string::npos &&
                sink.str().find("save.host_load act=lshold_rearm ok=1 why=host_load hl=2") != std::string::npos,
            "R5-audit9: hostinvFollow skips pre_autosave when pawn is dead and executes load immediately");
    }

    // 14. Recycled-pointer Host reload (pw -> 0 -> same Id) triggers save.host_load & bumps N.hl
    // (does NOT fire save.host_save)
    {
        std::ostringstream sink;
        World w = makeWorld("t14_r51_host_recycled_pawn", sink);
        w.host = true;
        w.flags["hostinvsave"] = 0;
        w.flags["wpkg"] = 0;
        w.flags["sxjoin"] = 0;
        w.pw = 100;
        w.kh = 3;
        w.gen = 10;
        w.stamp = "STEAM=1:1;NULL=-";
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // arms first N.pend
        w.t += 12.0;
        tick100(); // host_ready (hl=0, hs=0)
        std::string b0 = n7B();
        chk(b0.find(",0,0,3,") == 0, "R5.1-1a.setup: initial host_ready sets hl=0 hs=0");

        // Stamp changes right before reload, then pawn unloads (pw=0) and returns at exact same Id (pw=100)
        w.stamp = "STEAM=2:2;NULL=-";
        w.t += 3.0;
        tick100(); // arms N.sv pending host_save
        w.pw = 0;
        w.t += 1.0;
        tick100();  // sees !valid(pw) -> sets N.lostPawn = true
        w.pw = 100; // recycled exact same pointer!
        w.t += 1.0;
        tick100(); // sees N.lostPawn -> enters reload branch, resets N.sv, arms N.pend
        w.t += 12.0;
        tick100(); // settles -> bumps hl=1 (must NOT fire save.host_save!)
        std::string b1 = n7B();
        chk(b1.find(",1,0,3,") == 0 && sink.str().find("save.host_load hl=1") != std::string::npos &&
                sink.str().find("save.host_save") == std::string::npos,
            "R5.1-1a: recycled-pointer Host reload triggers save.host_load, bumps hl=1, no false host_save");
    }

    // 15. loadBegins() increment while pw stays identical triggers save.host_load & bumps N.hl
    {
        std::ostringstream sink;
        World w = makeWorld("t15_r51_host_loadbegins_seq", sink);
        w.host = true;
        w.flags["hostinvsave"] = 0;
        w.flags["wpkg"] = 0;
        w.flags["sxjoin"] = 0;
        w.pw = 100;
        w.kh = 4;
        w.gen = 11;
        w.loadN = 1;
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // first pawn captures hldReloadSeq=1
        w.t += 12.0;
        tick100(); // host_ready (hl=0)
        chk(n7B().find(",0,0,4,") == 0, "R5.1-1b.setup: initial host_ready sets hl=0");

        // loadBegins() increments to 2 while still on OLD pawn: must cancel N.sv without premature hl bump
        w.loadN = 2;
        w.t += 1.0;
        tick100();
        w.t += 12.0;
        tick100(); // still on old pawn -> must NOT bump hl prematurely!
        chk(n7B().find(",0,0,4,") == 0, "R5.1-1b.old: loadBegins on old pawn does not prematurely bump hl");
        // Now old pawn unloads briefly (0.1 s) and returns at identical recycled pointer (100)
        w.pw = 0;
        w.t += 0.1;
        tick100();
        w.pw = 100;
        w.t += 0.1;
        tick100(); // hldReloadPend + lostPawn -> arms N.pend on new pawn!
        w.t += 12.0;
        tick100(); // settles -> bumps hl=1
        chk(n7B().find(",1,0,4,") == 0 && sink.str().find("save.host_load hl=1 gen=11 kh=4") != std::string::npos,
            "R5.1-1b: loadBegins() + brief unload at identical pw triggers save.host_load & bumps hl=1");
    }

    // 16. hostinvFollow cooldown + load_in_flight guards prevent concurrent XLoadLastSave spam
    {
        std::ostringstream sink;
        World w = makeWorld("t16_r51_hostinv_guards", sink);
        w.flags["hostinvsave"] = 1;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // init session

        // 1) Blocked when !valid(pawn())
        w.pw = 0;
        w.t += 1.0;
        n7Follow();
        chk(w.loadLastSaveN == 0 && w.lsholdRearmN == 0 &&
                sink.str().find("save.host_load act=skip why=load_in_flight src=qdiv lshold=0 pawn=0") !=
                    std::string::npos,
            "R5.1-2a: hostinvFollow blocked when pawn is invalid");

        // 2) Blocked when lsholdBusy() is true
        w.pw = 1000;
        w.lsholdBusyFlag = true;
        w.t += 1.0;
        n7Follow();
        chk(w.loadLastSaveN == 0 && w.lsholdRearmN == 0 &&
                sink.str().find("save.host_load act=skip why=load_in_flight src=qdiv lshold=1 pawn=1") !=
                    std::string::npos,
            "R5.1-2b: hostinvFollow blocked when lsholdBusy is true");

        // 3) Calling hostinvFollow("qdiv") 4 times in a row calls loadLastSave() only ONCE; next 3 hit load_cooldown
        w.lsholdBusyFlag = false;
        w.t += 1.0;
        for (int i = 0; i < 4; ++i)
        {
            n7Follow();
            w.t += 0.5;
        }
        size_t cdCount = 0;
        {
            std::string s = sink.str();
            size_t pos = 0;
            const std::string needle = "save.host_load act=skip why=load_cooldown src=qdiv";
            while ((pos = s.find(needle, pos)) != std::string::npos)
            {
                ++cdCount;
                pos += needle.size();
            }
        }
        chk(w.loadLastSaveN == 1 && w.lsholdRearmN == 1 && cdCount == 3,
            "R5.1-2c: 4 consecutive hostinvFollow('qdiv') calls run loadLastSave once and skip 3 via load_cooldown");

        // 4) Pawn unload+return clears cooldown via n7Client() tick
        w.pw = 0;
        tick100();   // hostinvSawUnload = true
        w.pw = 1000; // even recycled pointer!
        tick100();   // clears hostinvLoadAt cooldown
        w.t += 0.5;
        n7Follow();
        chk(w.loadLastSaveN == 2 && w.lsholdRearmN == 2,
            "R5.1-2d: pawn unload+return clears hostinvLoadAt cooldown so subsequent load proceeds");
    }

    // 17. n7Host() keeps s2m_vault::host_set_timeline updated and refuses sxHost on curLb tick
    {
        std::ostringstream sink;
        World w = makeWorld("t17_r6_host_timeline_and_epoch", sink);
        w.host = true;
        w.wpAsync = true;
        w.wpPollDone = false;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["sxjoin"] = 1;
        w.pw = 100;
        w.kh = 4;
        w.gen = 10;
        w.loadN = 1;
        rawWrite(w.root / "B" / "quest_log.id", CID + "\n");
        g_tlStub = TimelineStub{};
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // N.pend armed -> busy=true, cid=CID, kh=-1
        chk(g_tlStub.calls >= 1 && g_tlStub.cid == CID && g_tlStub.kh == -1 && g_tlStub.busy,
            "R6-12a: host_set_timeline receives cid and busy=true while N.pend is active");

        w.t += 12.0;
        tick100(); // settles -> starts async wpFreezeStart -> wpFreezing=true, kh=4, busy=true
        chk(g_tlStub.cid == CID && g_tlStub.kh == 4 && g_tlStub.busy,
            "R6-12b: host_set_timeline updates kh=4 while wpFreezing=true");

        w.wpPollDone = true;
        w.t += 1.0;
        tick100(); // freeze finishes -> busy=false
        chk(g_tlStub.cid == CID && g_tlStub.kh == 4 && !g_tlStub.busy,
            "R6-12c: host_set_timeline clears busy=false once wpFreeze completes");

        // Now loadBegins increments on old pawn -> sxHost MUST receive kh=-1 on that exact tick & timeline busy=true
        w.sxHostArgs.clear();
        w.loadN = 2;
        w.t += 1.0;
        tick100();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == -1 && g_tlStub.busy,
            "R6-13.2: curLb > hldReloadSeq forces sxHost(-1) on the exact same tick and marks timeline busy=true");
    }

    // 18. Audit 3 #4: n7HL() sets N.sxLd = true and calls E->sxHost(-1) when sxjoin=1 before returning #HLD
    {
        std::ostringstream sink;
        World w = makeWorld("t18_a3_4_n7hl_sxhost", sink);
        w.host = true;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["sxjoin"] = 1;
        w.flags["n7early"] = 1;
        w.pw = 100;
        w.kh = 5;
        w.loadN = 1;
        w.loadGuid = G1;
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // arm N.pend
        w.t += 12.0;
        tick100(); // host_ready
        w.wpAsync = true;
        w.wpPollDone = true;
        w.t += 12.0;
        // Baseline n7HL at loadN=1
        std::string h0 = n7HL();
        chk(h0.rfind("1,", 0) == 0, "A3-#4a: baseline n7HL reflects loadN=1");
        w.sxHostArgs.clear();
        w.loadN = 2;
        w.loadGuid = G2;
        std::string h1 = n7HL();
        chk(h1.rfind("2,", 0) == 0 && !w.sxHostArgs.empty() && w.sxHostArgs.back() == -1,
            "A3-#4b: n7HL immediately calls E->sxHost(-1) when loadBegins increments");
    }

    // 19. Audit 3 #5: n7Early rearmed + !inFlight forces hostinvFollow on hl > N.hl and clears N.dieGo
    {
        std::ostringstream sink;
        World w = makeWorld("t19_a3_5_rearmed_early", sink);
        w.flags["hostinvsave"] = 1;
        w.flags["n7early"] = 1;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        w.parts["HLD"] = "1,3," + G1;
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // hl=1
        w.t += 1.0;
        tick100(); // hldSeen=1
        // Client starts a normal host_load at t=2 (hl=2)
        w.t += 1.0;
        w.parts["B"] = "5,3," + CID + ",2,0,3,abc";
        tick100();
        chk(w.loadLastSaveN == 1, "A3-#5a: initial hl=2 loadLastSave fired");
        // While loadRecent is true, HLD=2 arrives -> act=rearm (skipped reload!)
        w.t += 1.0;
        w.parts["HLD"] = "2,3," + G2;
        tick100();
        chk(w.loadLastSaveN == 1 &&
                sink.str().find("save.early act=rearm why=hostinvsave_in_flight") != std::string::npos,
            "A3-#5b: HLD while loadRecent rearms without loading");
        // Client finishes the hl=2 load (new pawn) -> clears hostinvLoadAt (inFlight=false), and dieGo armed
        w.t += 1.0;
        w.pw = 200;
        n7DieFollow();
        tick100();
        // Now hl=3 arrives with SAME kh=3 as rearmed HLD -> must force hostinvFollow and clear dieGo!
        w.t += 1.0;
        w.parts["B"] = "5,3," + CID + ",3,0,3,abc";
        tick100();
        chk(w.loadLastSaveN == 2 && w.lsholdRearmN == 2 &&
                sink.str().find("save.early act=retry_hostinv hl=3 kh=3 early_kh=3 why=rearmed") != std::string::npos,
            "A3-#5c: rearmed early with !inFlight forces hostinvFollow even when kh == e.kh");
        // Verify dieGo was cleared by arming n7DieFollow again -> must log save.die act=arm
        sink.str("");
        n7DieFollow();
        chk(sink.str().find("save.die act=arm") != std::string::npos,
            "A3-#5d: N.dieGo was cleared on hl > N.hl && N.early branch");
    }

    // 20. Audit 3 #6: syncHostTimeline not stuck busy when wpkg=0 || sxjoin=0, and calls vaultHostLoad directly
    {
        std::ostringstream sink;
        World w = makeWorld("t20_a3_6_wpkg_off_timeline", sink);
        w.host = true;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 0;
        w.flags["sxjoin"] = 0;
        w.pw = 100;
        w.kh = 4;
        w.loadN = 1;
        w.loadGuid = G1;
        g_tlStub = TimelineStub{};
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        tick100(); // arms N.pend -> busy=true
        chk(g_tlStub.busy, "A3-#6a: timeline busy=true while N.pend active");
        w.t += 12.0;
        tick100(); // resolves N.pend with wpkg=0, sxjoin=0 -> calls vaultHostLoad directly and busy=false
        chk(w.vaultLoadN == 1 && !g_tlStub.busy,
            "A3-#6b: wpkg=0/sxjoin=0 calls vaultHostLoad directly and timeline clears busy=false");
    }

    // 21. Audit 3 #7: hostinvPendPoll clears N.hostinvPendAt unconditionally after 15s timeout even if loadLastSave
    // fails
    {
        std::ostringstream sink;
        World w = makeWorld("t21_a3_7_pend_timeout_clear", sink);
        w.flags["hostinvsave"] = 1;
        w.loadOk = false; // make loadLastSave fail!
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        w.parts["B"] = "5,3," + CID + ",1,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // hl=1
        w.t += 1.0;
        w.parts["B"] = "5,3," + CID + ",2,0,3,abc"; // hl=2, no local save -> pre_autosave arms hostinvPendAt
        tick100();
        chk(sink.str().find("save.host_load act=pre_autosave ok=1") != std::string::npos,
            "A3-#7a: pre_autosave armed hostinvPendAt");
        w.t += 16.0;
        tick100(); // 15s timeout fires, hostinvExecLoad fails (w.loadOk=false)
        chk(w.loadLastSaveN == 1 && sink.str().find("save.host_load act=pre_autosave_timeout") != std::string::npos,
            "A3-#7b: 15s timeout fires once");
        sink.str("");
        w.t += 1.0;
        tick100(); // must NOT re-trigger pre_autosave_timeout!
        chk(w.loadLastSaveN == 1 && sink.str().find("pre_autosave_timeout") == std::string::npos,
            "A3-#7c: hostinvPendAt cleared unconditionally so timeout does not spam");
    }

    // 22. R7.1: lsHostUp() gates E->sxHost while N.pend/vaultHostLoad still advance, !valid(pw) forces -1,
    // and host_session_end() clears N.addr/N.kh/N.pend/N.sxLd and calls E->sxHost(-1).
    {
        std::ostringstream sink;
        World w = makeWorld("t22_r7_1_host_up_and_session_end", sink);
        w.host = true;
        w.hostUp = false;
        w.flags["hostinvsave"] = 1;
        w.flags["wpkg"] = 1;
        w.flags["sxjoin"] = 1;
        w.pw = 100;
        w.kh = 7;
        w.loadN = 1;
        w.loadGuid = G1;
        reset();
        bind(&w);
        setLootSids({});
        qs().qlOk = true;
        qs().rbAddrKnown = true;
        w.wpAsync = true;
        w.wpPollDone = true;
        tick100(); // arms N.pend
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == -1, "R7.1a: sxHost(-1) while N.pend active");
        w.t += 12.0;
        w.sxHostArgs.clear();
        tick100(); // resolves N.pend -> starts wpFreezeBegin (completes synchronously with wpPollDone)
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == -1,
            "R7.1b: sxHost(-1) even on N.pend resolution when lsHostUp=false");
        w.t += 1.0;
        w.sxHostArgs.clear();
        tick100(); // wpFreezeFinish ran -> vaultHostLoad ran & N.sxLd=false, STILL lsHostUp=false!
        chk(w.vaultLoadN == 1 && !w.sxHostArgs.empty() && w.sxHostArgs.back() == -1,
            "R7.1c: vaultHostLoad still prepared in background while sxHost remains gated at -1 until lsHostUp=true");
        w.hostUp = true;
        w.t += 1.0;
        w.sxHostArgs.clear();
        tick100();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == 7,
            "R7.1d: once lsHostUp=true, sxHost immediately receives *N.kh (7)");
        // Losing pawn immediately forces sxHost(-1) on the exact tick !valid(pw)
        w.pw = 0;
        w.t += 1.0;
        w.sxHostArgs.clear();
        tick100();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == -1,
            "R7.1e: !valid(pw) immediately passes -1 to sxHost on that tick");
        // Restore pawn and test host_session_end() clearing N.addr / N.kh / N.pend / N.sxLd
        w.pw = 100;
        w.t += 0.2;
        tick100();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == 7, "R7.1f: pawn recovered -> sxHost(7) active");
        w.sxHostArgs.clear();
        host_session_end();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == -1,
            "R7.1g: host_session_end() immediately calls E->sxHost(-1)");
        // Subsequent session with same pawn address must treat it as fresh N.pend (no leaked N.kh=7!)
        w.kh = 12;
        w.t += 1.0;
        w.sxHostArgs.clear();
        tick100();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == -1,
            "R7.1h: after host_session_end(), same pawn address re-arms N.pend and refuses old N.kh");
        w.t += 12.0;
        w.sxHostArgs.clear();
        tick100();
        w.t += 1.0;
        w.sxHostArgs.clear();
        tick100();
        chk(!w.sxHostArgs.empty() && w.sxHostArgs.back() == 12, "R7.1i: new session settles with new N.kh=12");
    }

    // Track 11E: Clean-Sheet Save & Vault Phases 0-2 unit tests
    {
        // 1. nola_tlv round-trip, unknown tag forward-compat skip, and XXH64 tamper rejection
        s2m_vault::meta::EnvEnvelope env;
        env.header.hguid = "0123456789ABCDEF0123456789ABCDEF";
        env.header.cid = "camp11";
        env.header.kh = 42;
        env.header.pak_sig = "sig_abc";
        env.header.host_ckey = "hostkey001";
        env.world.quest_log = "q1\nq2\n";
        env.world.dobj_broken = {"Bench_1", "Crate_2"};
        s2m_vault::meta::EnvPlayer pl;
        pl.ckey = "cli123";
        pl.hp = 88.5f;
        pl.radiation = 0.25f;
        pl.bleeding = 0.1f;
        pl.hunger = 12.0f;
        pl.sleepiness = 5.0f;
        pl.thirst = 3.0f;
        pl.money = 9999;
        pl.active_hand_slot = 3;
        pl.worn.push_back({12, 15, "Medkit"});
        pl.pack.push_back({2, "AK74"});
        env.players[pl.ckey] = pl;

        std::vector<uint8_t> bin = s2m_vault::meta::encode_envelope(env);
        // Append an unknown tag inside a fresh TLV frame to test forward-compat skip
        std::span<const uint8_t> topBody;
        std::string err;
        chk(nola::tlv::unpack_frame(bin, topBody, nullptr, &err), "11E-tlv: unpack encoded envelope");
        nola::tlv::Writer fwdW;
        fwdW.write_span(0x7FE0, std::vector<uint8_t>{1, 2, 3, 4});
        std::vector<uint8_t> combined(topBody.begin(), topBody.end());
        combined.insert(combined.end(), fwdW.bytes().begin(), fwdW.bytes().end());
        std::vector<uint8_t> fwdBin = nola::tlv::pack_frame(combined);

        s2m_vault::meta::EnvEnvelope dec;
        chk(s2m_vault::meta::decode_envelope(fwdBin, dec, &err) && dec.header.kh == 42 &&
                dec.world.dobj_broken.size() == 2 && dec.players["cli123"].worn.size() == 1 &&
                dec.players["cli123"].worn[0].stack_count == 15 && dec.players["cli123"].active_hand_slot == 3,
            "11E-tlv: round-trip preserves quickslot stack_count=15, hand slot, dobj_broken & skips unknown tags");

        fwdBin[fwdBin.size() - 1] ^= 0x55;
        chk(!s2m_vault::meta::decode_envelope(fwdBin, dec, &err) && err == "bad_xxh64",
            "11E-tlv: XXH64 rejects tampered frame");

        // 2. FastCDC delta test: 22 MB synthetic save, insert 37 bytes near start -> < 3% literal & bit-exact rebuild
        const size_t k22Mb = 22u * 1024u * 1024u;
        std::vector<uint8_t> baseBuf(k22Mb);
        uint64_t rng = 0x123456789ABCDEF0ULL;
        for (size_t i = 0; i < k22Mb; i += 8)
        {
            rng ^= rng >> 12;
            rng ^= rng << 25;
            rng ^= rng >> 27;
            uint64_t v = rng * 0x2545F4914F6CDD1DULL;
            size_t rem = std::min<size_t>(8, k22Mb - i);
            std::memcpy(baseBuf.data() + i, &v, rem);
        }
        std::vector<uint8_t> targetBuf;
        targetBuf.reserve(k22Mb + 37u);
        targetBuf.insert(targetBuf.end(), baseBuf.begin(), baseBuf.begin() + 256);
        for (int k = 0; k < 37; ++k)
            targetBuf.push_back(static_cast<uint8_t>('A' + (k % 26)));
        targetBuf.insert(targetBuf.end(), baseBuf.begin() + 256, baseBuf.end());

        auto baseIdx = nola::cdc::build_index("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", baseBuf);
        auto targetIdx = nola::cdc::build_index("BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB", targetBuf);
        nola::cdc::Codec idCodec{[](const std::string &in, std::string &out, std::string &) {
                                     out = in;
                                     return true;
                                 },
                                 [](const std::string &in, uint32_t, std::string &out, std::string &) {
                                     out = in;
                                     return true;
                                 }};
        std::vector<uint8_t> dframe;
        nola::cdc::DeltaStats dst;
        chk(nola::cdc::encode_delta(targetIdx, &baseIdx, &idCodec, dframe, &dst, &err),
            "11E-cdc: encode_delta 22MB succeeds");
        const double litPct = (100.0 * static_cast<double>(dst.literalBytes)) / static_cast<double>(targetBuf.size());
        chk(litPct < 3.0 && dst.hitChunks > 1000, "11E-cdc: 37B insert emits < 3% literal bytes");
        std::vector<uint8_t> rebuilt;
        chk(nola::cdc::decode_delta(dframe, baseIdx.raw, baseIdx.contentId, &idCodec, rebuilt, &err) &&
                rebuilt == targetBuf,
            "11E-cdc: bit-exact 22MB reconstruction from delta");
        std::string flippedBase = baseIdx.contentId;
        for (char &ch : flippedBase)
        {
            if (ch >= 'a' && ch <= 'f')
                ch = static_cast<char>(ch - 'a' + 'A');
            else if (ch >= 'A' && ch <= 'F')
                ch = static_cast<char>(ch - 'A' + 'a');
        }
        chk(flippedBase != baseIdx.contentId, "11E-cdc-case: the case-flipped contentId differs from the stored one");
        std::vector<uint8_t> rebuiltCase;
        chk(nola::cdc::decode_delta(dframe, baseIdx.raw, flippedBase, &idCodec, rebuiltCase, &err) &&
                rebuiltCase == targetBuf,
            "11E-cdc-case: a case-flipped base contentId decodes the delta base");

        // 3. 5-gate 0xBF forward-compat decision
        lsh::Gate lg{};
        lg.flag = 1;
        lg.sxjoin = 1;
        lg.wpkg = 1;
        lg.client = true;
        lg.loadDelegate = true;
        lg.loadBegan = true;
        lg.code = 0;
        lg.rawNum = 22000000;
        lg.rawHead = 0xBF;
        lg.relay = true;
        lg.joined = false;
        chk(lsh::decide(lg) == lsh::Why::hold && lsh::strip_wanted(lg, 1),
            "11E-5gate: ver=0xBF accepted by lsh::decide and strip_wanted");
        lg.rawHead = 0x55;
        chk(lsh::decide(lg) == lsh::Why::badbuf && !lsh::strip_wanted(lg, 1),
            "11E-5gate: implausible ver=0x55 rejected");

        // 4. Store-aware .sav-linked GC safety
        std::unordered_set<std::string> dataSavs = {"H_LIVE1", "H_LIVE2"};
        std::vector<s2m_vault::meta::MetaGcEntry> metas;
        for (int i = 1; i <= 7; ++i)
            metas.push_back({"ORPHAN_" + std::to_string(i), static_cast<uint64_t>(100 + i)});
        metas.push_back({"H_LIVE1", 50});
        chk(s2m_vault::meta::select_nola_meta_gc_deletes(false, 1, dataSavs, metas, 5).empty(),
            "11E-gc: Main Menu SaveGames (isHostStore=false) deletes 0");
        chk(s2m_vault::meta::select_nola_meta_gc_deletes(true, 0, dataSavs, metas, 5).empty(),
            "11E-gc: coopsaves=0 disables GC completely");
        chk(s2m_vault::meta::select_nola_meta_gc_deletes(true, 1, {}, metas, 5).empty(),
            "11E-gc: empty Data\\*.sav set aborts GC safely");
        auto dels = s2m_vault::meta::select_nola_meta_gc_deletes(true, 1, dataSavs, metas, 5);
        std::sort(dels.begin(), dels.end());
        chk(dels.size() == 2 && dels[0] == "ORPHAN_1" && dels[1] == "ORPHAN_2",
            "11E-gc: Host store retains matched .sav + 5 newest orphans and deletes 2 oldest orphans");

        // A batch that wrote to two roots owes a GC scan to each, once, in first-written order.
        {
            s2m_vault::meta::GcOwed owed;
            owed.add(L"C:\\saves\\A\\Host\\", true);
            owed.add(L"C:\\saves\\B\\Host\\", true);
            owed.add(L"C:\\saves\\A\\Host\\", true);  // a second write to the first root adds nothing
            owed.add(L"", true);                      // no root resolved: nothing to scan
            owed.add(L"C:\\saves\\A\\Host\\", false); // the same path as a non-host store is a different scan
            chk(owed.roots.size() == 3 && owed.roots[0].path == L"C:\\saves\\A\\Host\\" && owed.roots[0].isHostStore &&
                    owed.roots[1].path == L"C:\\saves\\B\\Host\\" && !owed.roots[2].isHostStore,
                "11E-gc: a batch writing to two roots owes both, deduplicated, in first-written order");
        }

        // 5. clientarchgap=90 throttle
        World w2;
        reset();
        bind(&w2);
        w2.host = false;
        w2.flags["csave"] = 1;
        w2.flags["clientarchgap"] = 90;
        w2.t = 100.0;
        qs().n7SavedAt = 80.0; // only 20s elapsed < 90s
        vaultArchiveSave();
        chk(qs().n7Pair.kind == Pair::none, "11E-archgap: vaultArchiveSave throttled within 90s window");
        w2.t = 175.0; // 95s elapsed >= 90s
        vaultArchiveSave();
        chk(qs().n7Pair.kind == Pair::table, "11E-archgap: vaultArchiveSave fires once >= clientarchgap(90s)");

        // 6. Completed host_load_early on rollback (kh < e.kh) must NOT retry when hl advances
        {
            std::ostringstream sink;
            World w = makeWorld("t_11e_early_rollback", sink);
            w.flags["hostinvsave"] = 1;
            w.flags["n7early"] = 1;
            rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n5\tJ,q1,n1,go,s1\n");
            rawWrite(w.root / "saved/STEAM/SaveGames/Data" / (G1 + ".sav"), "AAAAAAAAAAAAAAAAAAAAAAAA-one");
            w.parts["B"] = "5,5," + CID + ",1,0,5,abc";
            w.parts["HLD"] = "1,5," + G1;
            reset();
            bind(&w);
            setLootSids({});
            tick100(); // hl=1, kh=5
            w.t += 1.0;
            tick100(); // hldSeen=1
            // Host rolls back to earlier save (kh=2 < old kh=5) -> HLD=2 triggers host_load_early
            w.t += 1.0;
            w.parts["HLD"] = "2,2," + G2;
            tick100();
            chk(w.loadLastSaveN == 1, "11E-early-rb-a: HLD=2 (kh=2) fires initial host_load_early");
            // Client completes load -> new pawn (w.pw=200) clears hostinvLoadAt & marks Early::completed
            w.t += 1.0;
            w.pw = 200;
            tick100();
            // Host B updates to hl=2, kh=2 -> must match Early::completed WITHOUT retry_hostinv!
            w.t += 1.0;
            w.parts["B"] = "5,2," + CID + ",2,0,2,abc";
            tick100();
            chk(w.loadLastSaveN == 1 && sink.str().find("save.early act=matched hl=2 kh=2") != std::string::npos &&
                    sink.str().find("retry_hostinv") == std::string::npos,
                "11E-early-rb-b: completed host_load_early on rollback matches hl=2 kh=2 without duplicate reload");
        }
    }

    // cs_wait autosave drain must replay held events as live events: a save in
    // flight only delays live quest events briefly, so draining them with the
    // historical (live=false) path would silently drop SequenceStart /
    // TeleportCharacter nodes and leave the client without the cutscene.
    {
        std::ostringstream sink;
        World w = makeWorld("t_cs_drain_complete", sink);
        w.flags["n7sv"] = 0; // keep record() to its applied-count bookkeeping only
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100(); // establish the autosave address
        qs().csWait.emplace();
        qs().csWait->at = w.t;
        qs().csWait->sig = w.stamp;
        w.parts["J"] =
            "900,X,TeleportCharacter_KorshToZov_New|901,X,E06_MQ02_SequenceStart_Skif_WakesUp|902,S,q1,true,go";
        w.t += 1.0;
        tick100(); // questIn holds all three while the save runs
        chk(qs().csQueue && qs().csQueue->size() == 3,
            "cs_wait drain: events are held in csQueue while csave is in flight");
        chk(qs().csQueue && sink.str().find("save.quest act=hold why=cs_wait") != std::string::npos,
            "cs_wait drain: hold during csave is logged");
        chk(sink.str().find("quest X") == std::string::npos,
            "cs_wait drain: held events are not replayed before the drain");
        w.parts.erase("J");
        w.stamp = "STEAM=2:2;NULL=-"; // the save file changed: csave completes
        w.t += 1.0;
        tick100();
        w.t += 6.0; // past csconfirm (5 s)
        tick100();  // csTick records and clears cs_wait
        chk(!qs().csWait.has_value(), "cs_wait drain: completed csave clears cs_wait");
        w.t += 1.0;
        tick100(); // csTick drains csQueue
        const std::string &out = sink.str();
        chk(out.find("quest X nil nil nil TeleportCharacter_KorshToZov_New true") != std::string::npos,
            "cs_wait drain: TeleportCharacter replays with live=true after csave completes");
        chk(out.find("quest X nil nil nil E06_MQ02_SequenceStart_Skif_WakesUp true") != std::string::npos,
            "cs_wait drain: SequenceStart replays with live=true after csave completes");
        chk(out.find("E06_MQ02_SequenceStart_Skif_WakesUp nil") == std::string::npos,
            "cs_wait drain: completed csave never drains SequenceStart with live=false");
        chk(out.find("save.quest act=drain ok=1") != std::string::npos,
            "cs_wait drain: drain outcome is traced per event");
        chk(out.find("save.csave act=drain queued=3 applied=3") != std::string::npos,
            "cs_wait drain: all three held events applied on drain");
        chk(!qs().csQueue.has_value(), "cs_wait drain: drain clears csQueue");
    }
    {
        std::ostringstream sink;
        World w = makeWorld("t_cs_drain_refused", sink);
        w.flags["n7sv"] = 0;
        rawWrite(w.root / "B" / "client_applied.txt", "#S2CA 1 " + CID + "\nW\t" + CID + "\n3\tJ,q1,n1,go,s1\n");
        w.parts["B"] = "5,3," + CID + ",0,0,3,abc";
        reset();
        bind(&w);
        setLootSids({});
        tick100();
        qs().csWait.emplace();
        qs().csWait->at = w.t;
        qs().csWait->sig = w.stamp;
        w.parts["J"] = "910,X,TeleportCharacter_DalinToZotov_New|911,X,E06_MQ02_SequenceStart_Skif_WakesUp";
        w.t += 1.0;
        tick100();
        chk(qs().csQueue && qs().csQueue->size() == 2,
            "cs_wait drain: events are held while the save runs (refusal case)");
        w.parts.erase("J");
        w.t += 11.0; // past cswait (10 s) with an unchanged save stamp: refused
        tick100();
        chk(!qs().csWait.has_value(), "cs_wait drain: refused csave clears cs_wait");
        w.t += 1.0;
        tick100(); // drain after refusal
        const std::string &out = sink.str();
        chk(out.find("quest X nil nil nil TeleportCharacter_DalinToZotov_New true") != std::string::npos,
            "cs_wait drain: TeleportCharacter replays with live=true after csave is refused");
        chk(out.find("quest X nil nil nil E06_MQ02_SequenceStart_Skif_WakesUp true") != std::string::npos,
            "cs_wait drain: SequenceStart replays with live=true after csave is refused");
        chk(out.find("E06_MQ02_SequenceStart_Skif_WakesUp nil") == std::string::npos,
            "cs_wait drain: refused csave never drains SequenceStart with live=false");
        chk(out.find("save.csave act=drain queued=2 applied=2") != std::string::npos,
            "cs_wait drain: both held events applied on drain after refusal");
    }
    // Quest event identity: autosave gate, (epoch, seq) dedupe across #J/#EV/held queues, #S ahead-counts, rejoin seed.
    {
        s2m_save::QState q;
        chk(!s2m_save::ev_held(q), "ev gate: idle save does not hold quest events");
        q.csWait.emplace();
        chk(s2m_save::ev_held(q), "ev gate: a pending autosave flush holds quest events");
        q.csWait.reset();
        q.csQueue = std::vector<s2m_save::QEv>{{"X", 5, 1}};
        chk(s2m_save::ev_held(q), "ev gate: queued autosave events hold quest events");
        q.csQueue->clear();
        chk(!s2m_save::ev_held(q), "ev gate: a drained queue releases quest events");

        q.evBase = 3400;
        chk(!s2m_save::ev_covered(q, "A", 5, 3401), "identity: a new event above the save is not covered");
        s2m_save::ev_mark(q, "A", 5, 3401);
        chk(s2m_save::ev_covered(q, "A", 5, 3401), "identity: the same (epoch, seq) applies once across channels");
        chk(!s2m_save::ev_covered(q, "A", 5, 3402), "identity: the same string at a distinct seq is not covered");
        s2m_save::ev_mark(q, "A", 5, 3402);
        chk(q.ap["A"] == 2, "identity: a repeated string at distinct seqs applies twice (qgap have exact)");
        chk(!s2m_save::ev_covered(q, "A", 6, 3401), "identity: a new host epoch forgets the old seqs");

        s2m_save::QState s;
        s.evBase = 3400;
        s.ap["Z"] = 1;
        chk(s2m_save::ev_covered(s, "Z", 5, 3000), "identity: an indexed event inside the loaded save uses its counts");
        chk(!s2m_save::ev_covered(s, "W", 5, 3000), "identity: inside the save, an uncounted string still applies");

        s2m_save::QState a;
        a.evBase = 3400;
        a.csAhead = s2m_save::Counts{{"S", 1}};
        chk(s2m_save::ev_covered(a, "S", 5, 3500), "ahead: a #S count covers the first delivery");
        chk(!s2m_save::ev_covered(a, "S", 5, 3501), "ahead: the #S count is consumed once");
        chk(a.ap["S"] == 1, "ahead: the covered occurrence is counted exactly once");

        // Rejoin: host log holds 3420 events; the joiner's loaded save covers 1..3400.
        s2m_evstream::Host hostLog;
        hostLog.reset(5, 3400);
        std::vector<std::string> items;
        for (int i = 1; i <= 3420; ++i)
            items.push_back("E" + std::to_string(i));
        hostLog.sync_from_log(items, 5);
        s2m_evstream::Client joiner;
        joiner.reset(3400);
        hostLog.on_join(0);
        chk(hostLog.emit(0).empty(), "rejoin: nothing is emitted to a joined view before its seed");
        const std::string seed = joiner.ack();
        chk(seed == "#EA:0,3400", "rejoin: the joiner reports its loaded-save cursor before it knows the epoch");
        hostLog.on_ack(0, std::string_view(seed).substr(4));
        const std::string batch = hostLog.emit(0);
        uint64_t skh = 0;
        chk(joiner.ingest(batch, skh), "rejoin: the first #EV batch is accepted");
        std::vector<uint64_t> got;
        joiner.drain(
            [&](uint64_t sq, const std::string &, bool) {
                got.push_back(sq);
                return true;
            },
            64);
        chk(!got.empty() && got.front() == 3401, "rejoin: #EV starts at saveKh + 1, never replaying 1..3400");
        chk(got.size() == 12 && got.back() == 3412, "rejoin: the batch serves 3401..3412 and nothing older");
        chk(joiner.ack() == "#EA:5,3412", "rejoin: the joiner acks its drained cursor in the host epoch");
        hostLog.on_ack(0, "5,3412");
        chk(hostLog.emit(0).find("3413:") != std::string::npos, "rejoin: the next batch resumes at 3413");

        // Unknown loaded-save base: tagged events dedupe on (epoch, seq), so a repeated string at a new seq applies.
        s2m_save::QState u;
        u.evBase = UINT64_MAX;
        chk(!s2m_save::ev_covered(u, "DUP", 5, 10), "unknown base: the first DUP at seq 10 applies");
        s2m_save::ev_mark(u, "DUP", 5, 10);
        chk(!s2m_save::ev_covered(u, "DUP", 5, 11), "unknown base: the same string at seq 11 is not dropped");
        s2m_save::ev_mark(u, "DUP", 5, 11);
        chk(s2m_save::ev_covered(u, "DUP", 5, 10), "unknown base: a redelivered (epoch, seq) stays covered");
        chk(u.ap["DUP"] == 2, "unknown base: both DUP deliveries are counted");

        // Host rollback: a new epoch restarts its log at a lower save kh, so the client takes those seqs again.
        auto mkBatch = [](uint64_t ep, uint64_t kh, uint64_t from, uint64_t to) {
            std::string s = "#EV:" + std::to_string(ep) + "," + std::to_string(kh) + ";";
            for (uint64_t q = from; q <= to; ++q)
            {
                if (q > from)
                    s += '|';
                s += std::to_string(q) + ":E" + std::to_string(q);
            }
            return s;
        };
        s2m_evstream::Client roll;
        roll.reset(3400);
        uint64_t rskh = 0;
        chk(roll.ingest(mkBatch(5, 3400, 3401, 3449), rskh), "rollback: the epoch 5 batch is accepted");
        roll.drain([](uint64_t, const std::string &, bool) { return true; }, 64);
        chk(roll.nextSeq == 3450, "rollback: epoch 5 drains through 3449");
        chk(roll.ingest(mkBatch(6, 3200, 3201, 3202), rskh),
            "rollback: a lower-seq batch of the new epoch is accepted");
        std::vector<uint64_t> back;
        roll.drain(
            [&](uint64_t sq, const std::string &, bool) {
                back.push_back(sq);
                return true;
            },
            64);
        chk(back.size() == 2 && back.front() == 3201, "rollback: the new epoch resumes at its saveKh + 1, not 3450");
    }

    // Host rollback drives the real Host and Client together: no stall, and no event skipped, whatever the client's
    // cursor was when the epoch changed.
    {
        const std::vector<std::string> live = ev_live(100);
        s2m_evstream::Host h;
        h.reset(1, 0);
        h.sync_from_log(live, 1);
        s2m_evstream::Client c;
        c.reset(0);
        std::vector<uint64_t> got;
        ev_run(h, c, UINT64_MAX, got);
        chk(h.ackV[0] == 100 && c.nextSeq == 101, "rollback, no save kh: the live log is acked through 100");
        got.clear();
        h.set_save_kh(0);
        h.sync_from_log(ev_rolled(live, 0, 50), 2);
        ev_run(h, c, UINT64_MAX, got);
        chk(got == ev_seqs(1, 50), "rollback, no save kh: a client ahead of a host with saveKh 0 replays 1..50");
        chk(c.nextSeq == 51 && h.ackV[0] == 50, "rollback, no save kh: client and host cursors settle at 50");
    }
    {
        const std::vector<std::string> live = ev_live(3450);
        s2m_evstream::Host h;
        h.reset(1, 0);
        h.sync_from_log(live, 1);
        s2m_evstream::Client c;
        c.reset(0);
        std::vector<uint64_t> got;
        ev_run(h, c, 3100, got);
        chk(h.ackV[0] == 3100 && c.nextSeq == 3101, "rollback, lagging client: the cursor stops at 3101");
        got.clear();
        h.set_save_kh(3200);
        h.sync_from_log(ev_rolled(live, 3200, 3210), 2);
        ev_run(h, c, UINT64_MAX, got);
        chk(got == ev_seqs(3101, 3210), "rollback, lagging client: 3101..3210 arrive with none skipped");
    }
    {
        const std::vector<std::string> live = ev_live(3450);
        s2m_evstream::Host h;
        h.reset(1, 0);
        h.sync_from_log(live, 1);
        s2m_evstream::Client c;
        c.reset(0);
        std::vector<uint64_t> got;
        ev_run(h, c, UINT64_MAX, got);
        chk(h.ackV[0] == 3450 && c.nextSeq == 3451, "rollback, ahead client: the live log is acked through 3450");
        got.clear();
        h.set_save_kh(3200);
        h.sync_from_log(ev_rolled(live, 3200, 3210), 2);
        ev_run(h, c, UINT64_MAX, got);
        chk(got == ev_seqs(3201, 3210), "rollback, ahead client: the ack clamps to the save and 3201..3210 arrive");
    }

    // Non-prefix host log truncation: middle non-live entries dropped while live tail survives.
    {
        const std::vector<std::string> oldLog{"N1", "N2", "N3", "N4", "N5", "N6", "L7", "L8", "L9", "L10"};
        const std::vector<std::string> kept{"N1", "N2", "N3", "L7", "L8", "L9", "L10"};
        s2m_evstream::Host h;
        h.reset(1, 6);
        h.sync_from_log(oldLog, 1);
        h.on_ack(0, "1,10");
        chk(h.ackV[0] == 10, "truncate: initial ack covers the pre-compaction log");
        h.truncate(kept.size(), 2, 3);
        h.set_save_kh(3);
        h.sync_from_log(kept, 2);
        chk(h.ackV[0] == 3, "truncate: ack clamps to the new save kh");
        chk(h.emit(0) == "#EV:2,3;4:L7|5:L8|6:L9|7:L10",
            "truncate: post-compaction emit carries kept live tail, not stale middle entries");
        chk(h.emit(1) == "#EV:2,3;1:N1|2:N2|3:N3|4:L7|5:L8|6:L9|7:L10",
            "truncate: full replay from ack 0 carries exact kept log");
    }

    // Same-epoch client reseed to a lower cursor: epoch-0 ack lowers ackV so replay does not stall.
    {
        const std::vector<std::string> live = ev_live(10);
        s2m_evstream::Host h;
        h.reset(5, 0);
        h.sync_from_log(live, 5);
        s2m_evstream::Client c;
        c.seed(0);
        std::vector<uint64_t> got;
        ev_run(h, c, UINT64_MAX, got);
        chk(h.ackV[0] == 10 && c.nextSeq == 11, "same-epoch reseed: initial stream settles at 10");
        got.clear();
        c.seed(3);
        chk(c.ack() == "#EA:0,3", "same-epoch reseed: freshly seeded client reports epoch 0 cursor");
        h.on_ack(0, "0,3");
        chk(h.ackV[0] == 3, "same-epoch reseed: host accepts epoch 0 cursor and lowers ackV");
        ev_run(h, c, UINT64_MAX, got);
        chk(got == ev_seqs(4, 10), "same-epoch reseed: host replays 4..10 without stalling");
        chk(h.ackV[0] == 10 && c.nextSeq == 11, "same-epoch reseed: cursors reconverge at 10");
    }

    // Client #EV seed gate: a recorded kh seeds at once; the 0 fallback waits for the pawn, a settled load and the
    // vault.
    {
        chk(s2m_save::ev_cli_seed_kh(3400, -1, false, true, false, true) == 3400,
            "seed: a recorded kh seeds through every gate");
        chk(s2m_save::ev_cli_seed_kh(-1, -1, false, false, true, false) == -1, "seed: no pawn yet means no zero seed");
        chk(s2m_save::ev_cli_seed_kh(-1, -1, true, true, true, false) == -1,
            "seed: a load still holding means no zero seed");
        chk(s2m_save::ev_cli_seed_kh(-1, -1, true, false, true, true) == -1,
            "seed: a running vault restore means no zero seed");
        chk(s2m_save::ev_cli_seed_kh(-1, -1, true, false, false, false) == -1,
            "seed: an unready round means no zero seed");
        chk(s2m_save::ev_cli_seed_kh(-1, -1, true, false, true, false) == 0,
            "seed: a settled pawn with no recorded kh seeds zero");
        chk(s2m_save::ev_cli_seed_kh(-1, 3400, false, true, false, true) == 3400,
            "seed: a seeded cursor is kept whatever the gates say");

        // Exhaustive parity between ev_cli_wait_why and ev_cli_seed_kh across all kh/seededKh/boolean combinations.
        const int khVals[] = {-1, 0, 5};
        const int64_t seededVals[] = {-1, 0, 5};
        bool parityOk = true;
        int combos = 0;
        for (int lkh : khVals)
            for (int64_t skh : seededVals)
                for (int mask = 0; mask < 16; ++mask)
                {
                    const bool hasPawn = (mask & 1) != 0;
                    const bool loadHold = (mask & 2) != 0;
                    const bool rbReady = (mask & 4) != 0;
                    const bool vaultBusy = (mask & 8) != 0;
                    const int64_t seed = s2m_save::ev_cli_seed_kh(lkh, skh, hasPawn, loadHold, rbReady, vaultBusy);
                    const char *why = s2m_save::ev_cli_wait_why(lkh, skh, hasPawn, loadHold, rbReady, vaultBusy);
                    const bool empty = why && why[0] == '\0';
                    if (empty != (seed >= 0))
                        parityOk = false;
                    ++combos;
                }
        chk(parityOk && combos == 144,
            "wait_why: empty if and only if ev_cli_seed_kh is non-negative across all 144 combinations");
        chk(std::string(s2m_save::ev_cli_wait_why(-1, -1, false, true, false, true)) == "pawn",
            "wait_why: pawn gate reports pawn first");
        chk(std::string(s2m_save::ev_cli_wait_why(-1, -1, true, true, false, true)) == "lshold",
            "wait_why: lshold gate reports lshold");
        chk(std::string(s2m_save::ev_cli_wait_why(-1, -1, true, false, false, true)) == "rb",
            "wait_why: rb gate reports rb");
        chk(std::string(s2m_save::ev_cli_wait_why(-1, -1, true, false, true, true)) == "vault",
            "wait_why: vault gate reports vault");
    }

    // Host and Client snapshots and pure diagnostic formatters: non-mutating and reflect state transitions.
    {
        s2m_evstream::Host h;
        h.reset(1, 6);
        const auto s0a = h.snapshot();
        const auto s0b = h.snapshot();
        chk(s0a == s0b && s0a.epoch == 1 && s0a.saveKh == 6 && s0a.logSize == 0 && s0a.seedMask == 0,
            "diag snap: initial host snapshot is pure and non-mutating");

        h.sync_from_log({"N1", "N2", "N3", "N4", "N5", "N6"}, 1);
        h.on_join(0);
        const auto sJoinA = h.snapshot();
        const auto sJoinB = h.snapshot();
        chk(sJoinA == sJoinB && sJoinA.logSize == 6 && sJoinA.seedMask == 1u,
            "diag snap: join sets view 0 seedPending bit without mutating on repeat snapshot");

        h.on_ack(0, "1,6");
        const auto sAck = h.snapshot();
        chk(sAck.ackV[0] == 6 && sAck.seedMask == 0u, "diag snap: seed ack clears seedPending bit and records ackV[0]");

        h.truncate(4, 2, 2);
        const auto sTruncA = h.snapshot();
        const auto sTruncB = h.snapshot();
        chk(sTruncA == sTruncB && sTruncA.epoch == 2 && sTruncA.saveKh == 2 && sTruncA.logSize == 0 &&
                sTruncA.ackV[0] == 2,
            "diag snap: truncate updates epoch, saveKh, logSize, and clamped ackV");

        const std::string truncLine = s2m_evstream::format_host_event("trunc", -1, sAck, sTruncA, false);
        chk(truncLine ==
                "quest.ev_host act=trunc view=-1 epoch_old=1 epoch_new=2 save_kh_old=6 save_kh_new=2 log_old=6 "
                "log_new=0 rebuilt=0 ack0=2 ack1=0 ack2=0 ack3=0 seed_pending=0",
            "diag format: host event line matches logfmt schema");

        h.set_save_kh(2);
        h.sync_from_log({"N1", "N2", "L3", "L4"}, 2);
        const auto sRebuilt = h.snapshot();
        chk(sRebuilt.epoch == 2 && sRebuilt.saveKh == 2 && sRebuilt.logSize == 4 && sRebuilt.ackV[0] == 2,
            "diag snap: post-truncate sync records rebuilt log size");

        s2m_evstream::Client c;
        c.seed(4, 1);
        const auto c0a = c.snapshot();
        const auto c0b = c.snapshot();
        chk(c0a == c0b && c0a.epoch == 0 && c0a.saveKh == 4 && c0a.nextSeq == 5 && c0a.seededKh == 4,
            "diag snap: client snapshot is non-mutating after seed");
        chk(s2m_evstream::format_cli_ack(c0a, true) == "quest.ev_ack epoch=0 acked=4 first=1",
            "diag format: client ack line formats first seed ack");

        uint64_t skh = 0;
        c.ingest("#EV:5,4;5:E5|6:E6", skh);
        const auto c1 = c.snapshot();
        chk(c1.epoch == 5 && c1.bufSize == 2 && c1.nextSeq == 5, "diag snap: client ingest snapshot records epoch/buf");
        chk(s2m_evstream::format_cli_epoch(c0a, c1, skh, 4) ==
                "quest.ev_epoch first=1 from=0 to=5 skh=4 next_before=5 next_after=5 base=4 seeded_kh=4 buf=2",
            "diag format: client epoch line formats first epoch transition");
    }

    // Untagged deliveries (seq 0) consume only a #S ahead-count; tagged events at or below the save read its string
    // counts; above an unknown base a tagged event never falls back to string counts.
    {
        s2m_save::QState n;
        n.evBase = 3400;
        n.csAhead = s2m_save::Counts{{"U", 1}};
        chk(s2m_save::ev_covered(n, "U", 5, 0), "untagged: a #S count covers an untagged delivery");
        chk(!s2m_save::ev_covered(n, "U", 5, 0), "untagged: the #S count is consumed once");
        chk(n.ap["U"] == 1, "untagged: the covered delivery is counted exactly once");

        s2m_save::QState z;
        z.evBase = 3400;
        z.ap["Z"] = 1;
        chk(s2m_save::ev_covered(z, "Z", 5, 3000), "inside the save: a tagged event dedupes against string counts");
        chk(!s2m_save::ev_covered(z, "W", 5, 3000), "inside the save: an uncounted string still applies");

        s2m_save::QState u;
        u.evBase = UINT64_MAX;
        u.ap["DUP"] = 1;
        chk(!s2m_save::ev_covered(u, "DUP", 5, 10), "unknown base: string counts never cover a tagged event at seq 10");
        s2m_save::ev_mark(u, "DUP", 5, 10);
        chk(!s2m_save::ev_covered(u, "DUP", 5, 11), "unknown base: the same string at seq 11 still applies");
    }

    // #SD fam=quest: the host's quest log and the client's applied counts hash the same multiset.
    {
        const std::vector<std::string> hostLog{"A", "B", "A", "C"};
        const uint64_t hostHash =
            s2m_save::applied_digest_log(hostLog, [](const std::string &ev) -> std::string_view { return ev; });
        const s2m_save::Counts cliApplied{{"A", 2}, {"B", 1}, {"C", 1}, {"Z", 0}};
        const uint64_t cliHash = s2m_save::applied_digest(cliApplied);
        chk(hostHash != 0 && hostHash == cliHash, "digest: a host log and the matching client counts hash identically");
        chk(s2m_save::applied_digest(s2m_save::Counts{{"A", 1}, {"B", 1}, {"C", 1}}) != cliHash,
            "digest: a changed count moves the hash");
    }

    fs::remove_all(base, ec);
    std::printf("UNIT %s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && std::string(argv[1]) == "--unit")
        return runUnitTests();
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: test_save <scenario> <rootdir> <loot_sids.txt>\n");
        return 2;
    }
    World w;
    w.root = argv[2];
    std::ofstream logf((w.root / "run.log").string(), std::ios::binary);
    w.out = &logf;
    std::vector<std::string> loot;
    {
        std::ifstream lf(argv[3]);
        std::string s;
        while (std::getline(lf, s))
        {
            if (!s.empty() && s.back() == '\r')
                s.pop_back();
            if (!s.empty())
                loot.push_back(s);
        }
    }
    reset();
    bind(&w);
    setLootSids(loot);
    std::ifstream sc(argv[1]);
    std::string line;
    int ln = 0;
    while (std::getline(sc, line))
    {
        ++ln;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        std::istringstream is(line);
        std::string c;
        is >> c;
        logf << "CMD " << line << "\n";
        if (c == "role")
        {
            std::string r;
            is >> r;
            w.host = r == "host";
        }
        else if (c == "flag")
        {
            std::string k, v;
            is >> k >> v;
            w.flags[k] = std::atof(v.c_str());
            w.flagTxt[k] = v;
        }
        else if (c == "t")
        {
            is >> w.t;
        }
        else if (c == "pawn")
        {
            is >> w.pw;
        }
        else if (c == "inv")
        {
            std::string s;
            int n;
            is >> s >> n;
            if (n > 0)
                w.inv[s] = n;
            else
                w.inv.erase(s);
        }
        else if (c == "invclear")
            w.inv.clear();
        else if (c == "loaded")
        {
            std::string s;
            int n;
            is >> s >> n;
            if (n > 0)
                w.loaded[s] = n;
            else
                w.loaded.erase(s);
        }
        else if (c == "money")
            is >> w.cash;
        else if (c == "pos")
            is >> w.lpos.x >> w.lpos.y >> w.lpos.z;
        else if (c == "rpos")
        {
            std::string a;
            is >> a;
            if (a == "none")
                w.hasR = false;
            else
            {
                w.hasR = true;
                w.rpos.x = std::atof(a.c_str());
                is >> w.rpos.y >> w.rpos.z;
            }
        }
        else if (c == "part")
        {
            std::string tg;
            is >> tg;
            w.parts[tg] = unesc(rest(is));
        }
        else if (c == "nopart")
        {
            std::string tg;
            is >> tg;
            w.parts.erase(tg);
        }
        else if (c == "peer")
        {
            std::string s;
            int live;
            is >> s >> w.psess >> live;
            w.pst = s == "up" ? 1 : (s == "silent" ? 2 : 0);
            w.plive = live != 0;
        }
        else if (c == "stamp")
        {
            std::string s = rest(is);
            if (s == "none")
                w.stamp.reset();
            else
                w.stamp = s;
        }
        else if (c == "savedir")
        {
            int v;
            is >> v;
            w.savedir = v != 0;
        }
        else if (c == "file")
        {
            std::string p;
            is >> p;
            rawWrite(w.root / p, unesc(rest(is)));
        }
        else if (c == "rm")
        {
            std::string p;
            is >> p;
            std::error_code ec;
            fs::remove(w.root / p, ec);
        }
        else if (c == "saveok")
        {
            int v;
            is >> v;
            w.saveOk = v != 0;
        }
        else if (c == "loadok")
        {
            int v;
            is >> v;
            w.loadOk = v != 0;
        }
        else if (c == "createok")
        {
            int v;
            is >> v;
            w.createOk = v != 0;
        }
        else if (c == "pullok")
        {
            int v;
            is >> v;
            w.pullOk = v != 0;
        }
        else if (c == "kh")
            is >> w.kh;
        else if (c == "gen")
        {
            std::string s;
            is >> s;
            if (s == "none")
                w.gen.reset();
            else
                w.gen = std::atoll(s.c_str());
        }
        else if (c == "qtab")
        {
            std::string s;
            is >> s;
            if (s == "none")
                w.qtab.reset();
            else
            {
                w.qtab.emplace();
                std::stringstream ss(s);
                std::string x;
                while (std::getline(ss, x, ','))
                    w.qtab->insert(x);
            }
        }
        else if (c == "busy")
        {
            int v;
            is >> v;
            w.busy = v != 0;
        }
        else if (c == "held")
            is >> w.held;
        else if (c == "frozen")
        {
            int v;
            is >> v;
            w.frozen = v != 0;
        }
        else if (c == "rcine")
        {
            int v;
            is >> v;
            w.rcine = v != 0;
        }
        else if (c == "downed")
        {
            int v;
            is >> v;
            w.down = v != 0;
        }
        else if (c == "emnosave")
        {
            int v;
            is >> v;
            w.emns = v != 0;
        }
        else if (c == "mm")
            is >> w.mm;
        else if (c == "rbaddr")
        {
            int v;
            is >> v;
            qs().rbAddrKnown = v != 0;
        }
        else if (c == "rbcheck")
        {
            int v;
            is >> v;
            qs().rbCheckPending = v != 0;
        }
        else if (c == "rbdone")
            qs().rbWait.reset();
        else if (c == "qlok")
        {
            int v;
            is >> v;
            qs().qlOk = v != 0;
        }
        else if (c == "sxget")
        {
            std::string st, id, items, q, wc;
            is >> st >> id >> w.sxMoney >> items >> q >> wc;
            w.sxState = st;
            w.sxId = id == "-" ? "" : id;
            w.sxItems = items == "-" ? "" : items;
            w.sxQs = q == "-" ? "" : q;
            w.sxW = wc == "-" ? "" : wc;
        }
        else if (c == "sxin")
        {
            is >> w.sxInSt >> w.sxInD;
        }
        else if (c == "wplast")
        {
            size_t n;
            is >> w.wpCid >> w.wpKh >> w.wpHs >> n;
            w.wpHave = true;
            w.wpFile = w.wpCid + "__" + (n >= 1 && n <= w.wants.size() ? w.wants[n - 1] : std::string("none")) + ".pkg";
        }
        else if (c == "wsp")
        {
            is >> w.wspSt >> w.wspD;
        }
        else if (c == "sxhost")
        {
            w.sxHostSt = rest(is);
        }
        else if (c == "sxinstall")
        {
            int ok;
            is >> ok >> w.sxInstG >> w.sxInstKh >> w.sxInstCid;
            w.sxInstOk = ok != 0;
        }
        else if (c == "sxsnap")
        {
            int ok, re;
            is >> ok >> w.sxSnapId >> w.sxSnapN >> w.sxSnapMoney >> w.sxSnapHand >> re;
            w.sxSnapOk = ok != 0;
            w.sxSnapReused = re != 0;
        }
        else if (c == "rw")
        {
            std::string q;
            is >> q;
            bool r = n7Rw(q);
            logf << "RET " << (r ? "true" : "false") << "\n";
        }
        else if (c == "out")
        {
            logf << "OUT N=" << csOut() << " B=" << n7B() << "\n";
        }
        else if (c == "tick")
            tick100();
        else if (c == "diefollow")
            n7DieFollow();
        else if (c == "go")
            n7Go(rest(is));
        else if (c == "hostload")
        {
            is >> w.loadGuid;
            w.loadN += 1;
        }
        else if (c == "hld")
        {
            logf << "OUT HLD=" << n7HL() << "\n";
        }
        else if (c == "ticks")
        {
            int n;
            double dt;
            is >> n >> dt;
            for (int i = 0; i < n; ++i)
            {
                tick100();
                w.t += dt;
            }
        }
        else
        {
            std::fprintf(stderr, "line %d: unknown command %s\n", ln, c.c_str());
            return 3;
        }
    }
    return 0;
}
