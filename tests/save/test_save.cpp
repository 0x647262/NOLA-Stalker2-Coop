#include "s2m_save.h"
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
    std::string sxHost(int k) override
    {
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

    // 7. Round 5 Component 2b: n7Follow() under hostinvsave=1 defers on HLD pending, then hl > N.hl follows (even on
    // same gen)
    {
        std::ostringstream sink;
        World w = makeWorld("t7_hostinv_hld_defer", sink);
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
        // Host begins reload -> HLD seq increments to 2 -> sets N.hldPendingAt
        w.t += 1.0;
        w.parts["HLD"] = "2,3," + G2;
        tick100();
        chk(sink.str().find("save.early act=defer why=hostinvsave") != std::string::npos,
            "R5-2b.1a: n7Early defers and arms hldPendingAt under hostinvsave=1");

        // Premature qdiv triggers n7Follow() while HLD is pending -> must defer, NEVER lock N.stage="load"
        w.t += 1.0;
        n7Follow();
        chk(n7Idle() && w.loadLastSaveN == 0 && w.lsholdRearmN == 0 &&
                sink.str().find("save.follow act=defer why=hostinvsave_hld_pending") != std::string::npos,
            "R5-2b.1b: n7Follow defers while HLD pending and keeps N.stage idle");

        // Subsequent hl > N.hl with SAME gen (g=5, no_step_loss) must still follow via lsholdRearm + loadLastSave!
        w.t += 5.0;
        w.parts["B"] = "5,3," + CID + ",2,0,3,abc";
        tick100();
        chk(w.lsholdRearmN == 1 && w.loadLastSaveN == 1 &&
                sink.str().find("save.host_load act=lshold_rearm ok=1 why=host_load hl=2") != std::string::npos,
            "R5-2b.2: hl > N.hl under hostinvsave=1 follows even when N.g == g (no_step_loss)");
    }

    // 8. Round 5 Component 2b: n7Follow() with no HLD pending under hostinvsave=1 runs lsholdRearm + loadLastSave (not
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

    // 9. Round 5 Component 2b: empty Client\Data\ guard triggers pre_autosave, then reloads once save appears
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

    // 10. Round 5 R1: Host reload under hostinvsave=1 with async wpFreezeStart does NOT bump hl until wpFreezePoll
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
        w.t += 1.0;
        tick100();
        std::string bDone = n7B();
        chk(bDone.find(",1,0,3,") == 0 && w.vaultLoadN == 1 &&
                sink.str().find("save.host_load hl=1 gen=10 kh=3") != std::string::npos,
            "R5-R1c: hl bumps to 1 and vaultHostLoad fires once wpFreezePoll completes");
    }

    // 11. Round 5 Component 5: leaveAsk returns 0 ("pawn dead: no save") when pawnAlive(pw) is false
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

    // 12. Round 5 Component 2b: n7Boot under hostinvsave=1 bootstraps when R.n==0 && !R.wc && kh>0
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

    // 14. Round 5.1 (1a): Recycled-pointer Host reload (pw -> 0 -> same Id) triggers save.host_load & bumps N.hl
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

    // 15. Round 5.1 (1b): loadBegins() increment while pw stays identical triggers save.host_load & bumps N.hl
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

    // 16. Round 5.1 (2): hostinvFollow cooldown + load_in_flight guards prevent concurrent XLoadLastSave spam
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

        // 4) Pawn unload + return clears cooldown via n7Client() tick
        w.pw = 0;
        tick100();   // hostinvSawUnload = true
        w.pw = 1000; // even recycled pointer!
        tick100();   // clears hostinvLoadAt cooldown
        w.t += 0.5;
        n7Follow();
        chk(w.loadLastSaveN == 2 && w.lsholdRearmN == 2,
            "R5.1-2d: pawn unload+return clears hostinvLoadAt cooldown so subsequent load proceeds");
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
