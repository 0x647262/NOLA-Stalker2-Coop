#include "s2m_evstream.h"
#include "s2m_quest.h"
#include "s2m_quest_share_logic.h"
#include "s2m_text.h"
#include "s2x_hot_logic.h"
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace s2m_quest
{
void on_view_join(int v);
}

extern "C" void s2m_quest_hot_flush();

namespace fs = std::filesystem;
using namespace s2m_quest;

static std::vector<std::string> OUTL;
static void emit(const std::string &s)
{
    OUTL.push_back(s);
}
static void stub(const std::string &s)
{
    emit("STUB " + s);
}

static std::string fmtnum(double v)
{
    char b[64];
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15)
        std::snprintf(b, sizeof b, "%lld", static_cast<long long>(v));
    else
        std::snprintf(b, sizeof b, "%.14g", v);
    return b;
}

static bool isnum(const std::string &s, double &v)
{
    if (s.empty())
        return false;
    char *e = nullptr;
    v = std::strtod(s.c_str(), &e);
    return e && *e == '\0';
}

struct World
{
    double t = 0;
    Id pw = 0;
    std::map<Id, std::map<std::string, int>> inv;
    double cash = 0;
    V3 pos;
    std::map<std::string, std::string> parts;
    std::optional<double> gs;
    bool aa = true, aaFail = false, dk = true, rk = true, mp = true, loadOk = true;
    std::string lead = "none";
    bool hostDlg = false, deny = false, settled = true, dead = false, keyd = false, invOpen = false, joinp = false;
    bool worldHeld = false;
    // inv_counts() answers from the fake inventory (native snapshot mode)
    bool natInv = false;
    // shared-pickup copies granted to this peer
    s2m_quest_share::Pins pins;
    // sids the engine flags as quest items on the pawn (the live quest bit)
    std::vector<std::string> liveQ;
    uint64_t epoch = 0;        // the local world epoch; 0 = none
    bool vaultRestore = false; // vault.restore is applying/just applied items
    int pakSchema = 2;         // NOLA pak schema; 2 (modern paks) unless a scenario sets 1 for the fold dedupe
    std::string busy;
    std::vector<std::pair<bool, bool>> dlgViews;
    std::string n7stage = "idle";
    std::string followTo;
    bool n7ok = true;    // n7_follow() accepts the reload
    bool lshold = false; // lshold is holding/splicing a reload
    Id hv = 0, inter = 0;
    std::string role = "client";
    std::map<std::string, std::string> flags;
    int peerState = 0, sessions = 0;
    bool loopback = false;
    int nviews = 1;
    std::map<int, std::map<std::string, std::string>> vparts;
    std::map<int, int> vstate, vsess;
    std::map<int, bool> vloop;
    std::map<int, V3> vpos;
    std::set<std::string> qbAct, dlgAns, muted, mqSids;
    std::deque<int> trigCodes;
    bool qbErr = false;
    bool unitMode = false;
    int loadedKh = -1;
    uint64_t loadedGen = 0;
    bool hotResume = false; // this process is a DLL reload resuming an active client session
    Id apPawn = 0;
    s2m_save::Counts saveAp;
    std::vector<std::pair<nola::LogLevel, std::string>> unitLogs;
};

static World Wd;
static fs::path BR, DATA;
static std::vector<std::string> LOOT;
static s2m_save::QState QS;
static s2m_save::Counts AP;

static std::string rd(const fs::path &p, bool &ok)
{
    std::ifstream f(p, std::ios::binary);
    ok = static_cast<bool>(f);
    if (!ok)
        return {};
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static bool wire_part(const char *tag, const std::string &sent, std::string &out)
{
    std::string pat = "#" + std::string(tag) + ":";
    std::string wire = !sent.empty() && sent[0] == '#' ? sent : pat + sent;
    size_t p = wire.find(pat);
    if (p == std::string::npos)
        return false;
    size_t b = p + pat.size(), e = wire.find('#', b);
    out = wire.substr(b, e == std::string::npos ? std::string::npos : e - b);
    return true;
}

struct FakeEnv final : Env
{
    double now() override
    {
        return Wd.t;
    }
    bool host() override
    {
        return Wd.role == "host";
    }
    double fl(const char *key, double def) override
    {
        auto it = Wd.flags.find(key);
        double v;
        if (it == Wd.flags.end() || !isnum(it->second, v))
            return def;
        return v;
    }
    std::string fls(const char *key) override
    {
        auto it = Wd.flags.find(key);
        return it == Wd.flags.end() ? std::string() : it->second;
    }
    void fset(const char *key, double v, const char *) override
    {
        Wd.flags[key] = fmtnum(v);
    }
    void log(const std::string &line) override
    {
        if (Wd.unitMode)
            Wd.unitLogs.emplace_back(nola::LogLevel::Info, line);
        emit("LOG " + line);
    }
    void log(nola::LogLevel lvl, const std::string &line) override
    {
        if (Wd.unitMode)
            Wd.unitLogs.emplace_back(lvl, line);
        emit("LOG " + line);
    }
    void screen(const char *id, const std::string &text, double secs) override
    {
        emit(std::string("SCREEN ") + id + " " + fmtnum(secs) + " " + text);
    }
    bool part(const char *tag, std::string &out) override
    {
        auto it = Wd.parts.find(tag);
        if (it == Wd.parts.end())
            return false;
        return wire_part(tag, it->second, out);
    }
    int peer_state() override
    {
        return Wd.peerState;
    }
    int peer_sessions() override
    {
        return Wd.sessions;
    }
    bool peer_loopback() override
    {
        return Wd.loopback;
    }
    int nviews() override
    {
        return Wd.nviews;
    }
    bool part_v(int v, const char *tag, std::string &out) override
    {
        if (v == 0)
            return part(tag, out);
        auto vi = Wd.vparts.find(v);
        if (vi == Wd.vparts.end())
            return false;
        auto it = vi->second.find(tag);
        if (it == vi->second.end())
            return false;
        return wire_part(tag, it->second, out);
    }
    int peer_state_v(int v) override
    {
        return v == 0 ? Wd.peerState : Wd.vstate[v];
    }
    int peer_sessions_v(int v) override
    {
        return v == 0 ? Wd.sessions : Wd.vsess[v];
    }
    bool peer_loopback_v(int v) override
    {
        return v == 0 ? Wd.loopback : Wd.vloop[v];
    }
    int view_pid(int v) override
    {
        return host() ? v + 1 : (v == 0 ? 0 : -1);
    }
    bool world_held() override
    {
        return Wd.worldHeld;
    }
    uint64_t localEpoch() override
    {
        return Wd.epoch;
    }
    bool look_ok() override
    {
        return true;
    }
    std::string look_put(const std::string &text) override
    {
        return "H" + std::to_string(text.size()) + text.substr(0, 4);
    }
    bool read(const std::string &name, std::string &out) override
    {
        bool ok;
        out = rd(BR / name, ok);
        return ok;
    }
    bool write(const std::string &name, const std::string &text) override
    {
        std::ofstream f(BR / name, std::ios::binary | std::ios::trunc);
        f << text;
        return static_cast<bool>(f);
    }
    bool append(const std::string &name, const std::string &text) override
    {
        std::ofstream f(BR / name, std::ios::binary | std::ios::app);
        f << text;
        return static_cast<bool>(f);
    }
    bool exists(const std::string &name) override
    {
        return fs::exists(BR / name);
    }
    bool remove(const std::string &name) override
    {
        std::error_code ec;
        return fs::remove(BR / name, ec);
    }
    bool rename(const std::string &a, const std::string &b) override
    {
        std::error_code ec;
        fs::rename(BR / a, BR / b, ec);
        return !ec;
    }
    bool data(const char *name, std::string &out) override
    {
        bool ok;
        out = rd(BR / name, ok);
        if (ok)
            return true;
        out = rd(DATA / name, ok);
        return ok;
    }
    int64_t unix_time() override
    {
        return 1700000000;
    }
    int rnd(int, int) override
    {
        return 4660;
    }
    std::optional<double> game_secs() override
    {
        return Wd.gs;
    }
    Id pawn() override
    {
        return Wd.pw;
    }
    Id pawn_pc() override
    {
        return Wd.pw;
    }
    bool pos(Id a, V3 &out) override
    {
        if (!a)
            return false;
        out = Wd.pos;
        return true;
    }
    bool view_pos(int v, V3 &out) override
    {
        auto it = Wd.vpos.find(v);
        if (it == Wd.vpos.end())
            return false;
        out = it->second;
        return true;
    }
    Id interacted(Id) override
    {
        return Wd.inter;
    }
    int count(Id obj, const std::string &sid) override
    {
        auto &m = Wd.inv[obj];
        auto it = m.find(sid);
        return it == m.end() ? 0 : it->second;
    }
    bool inv_counts(Id pw, std::map<std::string, int> &out) override
    {
        out.clear();
        if (!Wd.natInv)
            return false;
        for (const auto &kv : Wd.inv[pw])
            if (kv.second > 0)
                out[kv.first] = kv.second;
        return true;
    }
    int share_held(const std::string &sid, int have) override
    {
        return static_cast<int>(Wd.pins.held(sid, have));
    }
    bool nat_quest_sids(Id, std::vector<std::string> &out) override
    {
        out = Wd.liveQ;
        return Wd.natInv;
    }
    bool give(const std::string &sid, int n, std::string &) override
    {
        stub("createItem " + sid + " " + std::to_string(n));
        Wd.inv[Wd.pw][sid] += n;
        return true;
    }
    bool aa_present() override
    {
        return Wd.aa;
    }
    int trig_enter(const std::string &guid, int mode, std::string &info) override
    {
        stub(std::string("trig ") + guid + (mode == 0 ? " x" : mode == 1 ? " hold" : " leave"));
        info = "fake";
        if (!Wd.trigCodes.empty())
        {
            int r = Wd.trigCodes.front();
            Wd.trigCodes.pop_front();
            return r;
        }
        return 1;
    }
    int aa(const char *fn, const std::string &sid, std::string &err) override
    {
        if (!Wd.aa)
            return mgr_missing;
        stub(std::string("aa ") + fn + " " + sid);
        if (Wd.aaFail)
        {
            err = "falhou";
            return call_failed;
        }
        if (sid.rfind("S2QI_", 0) == 0 && std::string(fn) == "XStartQuestNodeBySID" && sid.size() > 5)
            Wd.inv[Wd.pw].erase(sid.substr(5));
        return call_ok;
    }
    int dk(const char *fn, const std::string &a, const std::string *b, int win, std::string &) override
    {
        if (!Wd.dk)
            return mgr_missing;
        std::string s = std::string("dk ") + fn + " " + a;
        if (b)
            s += " " + *b;
        if (win >= 0)
            s += win == 1 ? " true" : " false";
        stub(s);
        return call_ok;
    }
    int rk_bool(const std::string &var, bool v, std::string &) override
    {
        if (!Wd.rk)
            return mgr_missing;
        stub("rk XSetGlobalBool " + var + (v ? " true" : " false"));
        return call_ok;
    }
    bool load_last_save(std::string &err) override
    {
        if (!Wd.mp)
        {
            err = "CustomConsoleManagerMP ausente";
            return false;
        }
        stub("loadLastSave");
        if (!Wd.loadOk)
        {
            err = "falhou";
            return false;
        }
        return true;
    }
    bool journal(int *) override
    {
        return false;
    }
    Inv inv_snap(Id pw) override
    {
        Inv r;
        for (auto &s : LOOT)
        {
            int n = count(pw, s);
            if (n > 0)
                r.items[s] = n;
        }
        r.money = Wd.cash;
        return r;
    }
    double money(Id) override
    {
        return Wd.cash;
    }
    bool add_money(Id, int64_t d) override
    {
        stub("modifyMoney " + std::to_string(d));
        Wd.cash += static_cast<double>(d);
        return true;
    }
    bool qi_npcadd(const std::string &) override
    {
        return false;
    }
    std::optional<std::string> qr_npc(const std::string &) override
    {
        return std::nullopt;
    }
    bool nat_guid_listed(const std::string &) override
    {
        return false;
    }
    bool inv_open() override
    {
        return Wd.invOpen;
    }
    Id hovered() override
    {
        return Wd.invOpen ? Wd.hv : 0;
    }
    bool inv_call(const char *fn, std::string &) override
    {
        stub(std::string("invCall ") + fn);
        return true;
    }
    bool key_d() override
    {
        return Wd.keyd;
    }
    std::string bind_d() override
    {
        return "ok";
    }
    bool lead_mine() override
    {
        return Wd.lead != "none";
    }
    bool lead_dlg() override
    {
        return Wd.lead == "dlg";
    }
    bool host_dlg_open() override
    {
        return Wd.hostDlg;
    }
    bool busy(std::string &why) override
    {
        if (!Wd.busy.empty())
        {
            why = Wd.busy;
            return true;
        }
        BusyIn in;
        in.lead_dlg = lead_dlg();
        in.host_dlg = host_dlg_open();
        in.views = Wd.dlgViews;
        return busy_of(in, why);
    }
    bool trig_deny(const std::string &, const std::string &) override
    {
        return Wd.deny;
    }
    void trig_entered(const std::string &sid, double, double, double) override
    {
        stub("ldTrig " + sid);
    }
    void mq_seen(const std::string &) override
    {
    }
    bool mq_sid(const std::string &sid) override
    {
        return Wd.mqSids.count(sid) > 0;
    }
    void cj_cause(const std::string &sid) override
    {
        stub("cjCause " + sid);
    }
    void cj_before(const std::string &) override
    {
    }
    DeadRes qg_dead(Id, bool) override
    {
        DeadRes r;
        r.skip = Wd.dead;
        return r;
    }
    void qf_arm(const char *why) override
    {
        stub(std::string("qfArm ") + why);
    }
    bool n7_idle() override
    {
        return Wd.n7stage == "idle";
    }
    bool n7_follow() override
    {
        stub("n7Follow");
        if (!Wd.followTo.empty())
            Wd.n7stage = Wd.followTo;
        return Wd.n7ok;
    }
    bool lshold_busy() override
    {
        return Wd.lshold;
    }
    bool n7_rw(const std::string &) override
    {
        return false;
    }
    std::string n7_b() override
    {
        return "";
    }
    bool ql_settled() override
    {
        return Wd.settled;
    }
    bool join_pending() override
    {
        return Wd.joinp;
    }
    bool quest_muted(const std::string &q) override
    {
        return Wd.muted.count(q) > 0;
    }
    bool vault_restore_busy() override
    {
        return Wd.vaultRestore;
    }
    int nola_pak_schema() override
    {
        return Wd.pakSchema;
    }
    void cp_flush(const char *why) override
    {
        stub(std::string("cpFlush ") + why);
    }
    void campaign_rotated() override
    {
        stub("takenLoad");
    }
    s2m_save::QState &sq() override
    {
        return QS;
    }
    s2m_save::Counts &applied() override
    {
        if (Wd.unitMode)
        {
            if (Wd.pw != 0 && Wd.apPawn != Wd.pw)
            {
                Wd.apPawn = Wd.pw;
                QS.ap = Wd.saveAp;
                QS.evApplied.clear();
            }
            return QS.ap;
        }
        return AP;
    }
    int client_loaded_kh() override
    {
        return Wd.loadedKh;
    }
    uint64_t client_loaded_gen() override
    {
        return Wd.loadedGen;
    }
    bool hot_client_resume() override
    {
        return Wd.hotResume;
    }
    int qb_force(const std::string &node, const std::string &, const std::string &pin, bool fin,
                 std::string &err) override
    {
        stub("qbForce " + node + " " + (pin.empty() ? std::string("-") : pin) + (fin ? " fin" : " mid"));
        if (Wd.qbErr)
        {
            err = "falhou";
            return -1;
        }
        if (!fin)
            return 1;
        if (!Wd.qbAct.count(node))
            return 0;
        Wd.qbAct.erase(node);
        return 1;
    }
    bool dlg_has(const std::string &phrase) override
    {
        return Wd.dlgAns.count(phrase) > 0;
    }
    bool dlg_pick(const std::string &phrase, std::string &) override
    {
        stub("dlgPick " + phrase + " " + (qb_answer(phrase) ? "aceita" : "recusada"));
        Wd.dlgAns.clear();
        return true;
    }
};

static std::string unesc(const std::string &s)
{
    std::string r;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            char c = s[++i];
            r += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 's' ? ' ' : c;
        }
        else
            r += s[i];
    }
    return r;
}

static std::string outs()
{
    return out_qn() + out_w() + out_j() + out_qd() + out_s() + out_b() + out_qi();
}

static std::string tfs(bool b)
{
    return b ? "true" : "false";
}

static std::string retApplied(const Applied &a)
{
    if (!a.ok)
        return "RET false " + a.err + " nil";
    std::string r1 = a.r == 1 ? "true" : a.r == 0 ? "false" : "nil";
    return "RET true " + r1 + " " + (a.why ? *a.why : std::string("nil"));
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
    const fs::path base = fs::temp_directory_path() / "s2m_quest_unit_evstream";
    std::error_code ec;
    fs::remove_all(base, ec);
    static FakeEnv env;
    bind(&env);

    auto initUnit = [&](const std::string &sub, const std::string &role) {
        OUTL.clear();
        Wd = World{};
        Wd.unitMode = true;
        Wd.role = role;
        Wd.flags["qsync"] = "1";
        Wd.flags["qevstream"] = "1";
        Wd.flags["qrollback"] = "1";
        Wd.flags["qnode"] = "1";
        Wd.pw = 100;
        Wd.t = 10.0;
        QS = s2m_save::QState{};
        AP.clear();
        BR = base / sub;
        fs::create_directories(BR, ec);
        reset();
        role_changed();
    };

    auto driveHostToClient = [&](s2m_evstream::Host &h, int rounds) {
        for (int r = 0; r < rounds; ++r)
        {
            const std::string ev = h.emit(0);
            if (!ev.empty())
                Wd.parts["EV"] = ev.substr(4);
            else
                Wd.parts.erase("EV");
            tick100();
            const std::string ea = out_ea();
            if (ea.rfind("#EA:", 0) == 0)
                h.on_ack(0, std::string_view(ea).substr(4));
            Wd.t += 0.25;
        }
    };

    auto hostLogDigest = [](const s2m_evstream::Host &h) {
        return s2m_save::applied_digest_log(h.log,
                                            [](const s2m_evstream::Entry &e) -> std::string_view { return e.ev; });
    };

    // 1. Wired questRollback non-prefix compaction, #J logSeq reset, and qrollback=0 epoch stability.
    {
        initUnit("rollback_compaction", "host");
        {
            std::ofstream f(BR / "quest_log.txt", std::ios::binary | std::ios::trunc);
            f << "10.0\tJ,q1,s1,Start,N1\n"
                 "20.0\tJ,q1,s2,Start,N2\n"
                 "30.0\tJ,q1,s3,Start,N3\n"
                 "100.0\tJ,q1,s4,Start,N4\n"
                 "110.0\tJ,q1,s5,Start,N5\n"
                 "120.0\tJ,q1,s6,Start,N6\n";
        }
        Wd.gs = 50.0;
        tick1000();
        tick1000();
        tick1000();
        tick1000();
        tick1000(); // hit 1, latches base = 50.0
        Wd.gs = 51.0;
        console("s2q J q1 s7 Start L7");
        Wd.gs = 52.0;
        console("s2q J q1 s8 Start L8");
        Wd.gs = 53.0;
        console("s2q J q1 s9 Start L9");
        Wd.gs = 54.0;
        console("s2q J q1 s10 Start L10");
        tick100(); // syncs initial 10-entry log at epoch 1
        Wd.parts["EA"] = "1,10";
        tick100(); // acks 10 on view 0
        for (int hit = 0; hit < 2; ++hit)
        {
            Wd.gs = *Wd.gs + 1.0;
            for (int k = 0; k < 5; ++k)
                tick1000();
        }
        const std::string jAfter = out_j();
        chk(jAfter.find("@2:7") == std::string::npos && jAfter.find("@2:10") == std::string::npos,
            "questRollback: stale pre-compaction logSeq tags are cleared from #J");
        tick100(); // rebuilds evHost from compacted Q.log
        const std::string ev0 = out_ev_v(0);
        chk(ev0 == "#EV:2,3;4:J,q1,s7,Start,L7|5:J,q1,s8,Start,L8|6:J,q1,s9,Start,L9|7:J,q1,s10,Start,L10",
            "questRollback: compacted host emits kept live tail instead of stale N4..N6");
        const std::string ev1 = out_ev_v(1);
        chk(ev1 ==
                "#EV:2,3;1:J,q1,s1,Start,N1|2:J,q1,s2,Start,N2|3:J,q1,s3,Start,N3|4:J,q1,s7,Start,L7|5:J,q1,s8,Start,"
                "L8|6:J,q1,s9,Start,L9|7:J,q1,s10,Start,L10",
            "questRollback: view 1 at ack 0 receives exact compacted log");

        // Same compaction with qrollback=0 must not bounce epoch backwards on the following tick.
        initUnit("rollback_qrollback_off", "host");
        Wd.flags["qrollback"] = "0";
        {
            std::ofstream f(BR / "quest_log.txt", std::ios::binary | std::ios::trunc);
            f << "10.0\tJ,q1,s1,Start,N1\n120.0\tJ,q1,s2,Start,N2\n";
        }
        Wd.gs = 50.0;
        tick100();
        for (int hit = 0; hit < 3; ++hit)
        {
            Wd.gs = *Wd.gs + 1.0;
            for (int k = 0; k < 5; ++k)
                tick1000();
        }
        const std::string preEv = out_ev_v(0);
        tick100();
        const std::string postEv = out_ev_v(0);
        chk(preEv.empty() && postEv == "#EV:1,1;1:J,q1,s1,Start,N1",
            "questRollback with qrollback=0: keeps epoch 1 without bouncing G+2 -> G+1");
    }

    // 2. Client seed with hostinvsave=0 and sharedstash=0 uses stamped loaded kh, not 0 fallback.
    {
        initUnit("seed_flags_off", "client");
        Wd.flags["hostinvsave"] = "0";
        Wd.flags["sharedstash"] = "0";
        Wd.lshold = false;
        Wd.vaultRestore = false;
        Wd.loadedKh = 42;
        Wd.loadedGen = 1;
        tick100();
        chk(out_ea() == "#EA:0,42", "evCliSeed: stamped kh seeds cursor when hostinvsave=0 and sharedstash=0");
        chk(QS.evBase == 42, "evCliSeed: evBase matches stamped kh when both vault flags are off");

        initUnit("seed_missing_stamp", "client");
        Wd.flags["hostinvsave"] = "0";
        Wd.flags["sharedstash"] = "0";
        Wd.loadedKh = -1;
        Wd.loadedGen = 0;
        tick100();
        chk(out_ea() == "#EA:0,0" && QS.evBase == 0, "evCliSeed: missing stamp falls back to cursor 0 and evBase 0");
    }

    // 3. Wired Host + Client rollback with spliced reload achieves #SD fam=quest parity.
    {
        const std::string e1 = "J,q1,s1,Start,E1";
        const std::string e2 = "J,q1,s2,Start,E2";
        const std::string e3 = "J,q1,s3,Start,E3";
        const std::string e4 = "J,q1,s4,Start,E4";
        const std::string e6 = "J,q1,s6,Start,E6";
        const std::string e7 = "J,q1,s7,Start,E7";

        initUnit("rollback_with_reload", "client");
        Wd.loadedKh = 4;
        Wd.loadedGen = 1;
        Wd.saveAp = {{e1, 1}, {e2, 1}, {e3, 1}, {e4, 1}};

        s2m_evstream::Host h;
        h.reset(5, 4);
        h.sync_from_log({e1, e2, e3, e4, e2, e6}, 5);
        h.on_join(0);
        driveHostToClient(h, 6);
        chk(digest_applied() == hostLogDigest(h),
            "rollback reload: initial host log and client applied counts have matching quest digest");

        // Host rolls back to epoch 6, saveKh=2, and produces new live events including a string from 1..2.
        h.set_save_kh(2);
        h.sync_from_log({e1, e2, e1, e7}, 6);
        // Client reloads the rolled-back save: new pawn resets Q.ap from client_applied.txt, kh updates to 2.
        Wd.saveAp = {{e1, 1}, {e2, 1}};
        Wd.pw = 200;
        Wd.loadedKh = 2;
        Wd.loadedGen = 2;
        driveHostToClient(h, 6);
        chk(QS.evBase == 2, "rollback reload: evBase refreshes to the rolled-back save kh");
        chk(QS.ap[e1] == 2 && QS.ap[e7] == 1, "rollback reload: repeated string above new save kh applies");
        chk(digest_applied() == hostLogDigest(h), "rollback reload: quest digest matches host after rollback");
    }

    // 4. Wired Host + Client rollback with non-lshold paired reload (loadedKh unchanged): epoch change clamps evBase.
    {
        const std::string e1 = "J,q1,s1,Start,E1";
        const std::string e2 = "J,q1,s2,Start,E2";
        const std::string e3 = "J,q1,s3,Start,E3";
        const std::string e4 = "J,q1,s4,Start,E4";
        const std::string e6 = "J,q1,s6,Start,E6";
        const std::string e7 = "J,q1,s7,Start,E7";

        initUnit("rollback_paired_reload", "client");
        Wd.flags["hostinvsave"] = "0";
        Wd.loadedKh = 4;
        Wd.loadedGen = 1;
        Wd.saveAp = {{e1, 1}, {e2, 1}, {e3, 1}, {e4, 1}};

        s2m_evstream::Host h;
        h.reset(5, 4);
        h.sync_from_log({e1, e2, e3, e4, e2, e6}, 5);
        h.on_join(0);
        driveHostToClient(h, 6);
        chk(digest_applied() == hostLogDigest(h), "paired rollback: initial quest digest matches host");

        // Host rolls back to epoch 6, saveKh=2; client reloads locally (pawn swaps, Q.ap resets, loadedKh stays 4).
        h.set_save_kh(2);
        h.sync_from_log({e1, e2, e1, e7}, 6);
        Wd.saveAp = {{e1, 1}, {e2, 1}};
        Wd.pw = 200;
        driveHostToClient(h, 6);
        chk(QS.evBase == 2, "paired rollback: epoch change clamps stale evBase down to host saveKh");
        chk(QS.ap[e1] == 2 && QS.ap[e7] == 1, "paired rollback: repeated string in saveKh+1..oldEvBase is not dropped");
        chk(digest_applied() == hostLogDigest(h), "paired rollback: quest digest matches host after rollback");
    }

    // 5. Wired same-epoch reseed to lower kh: host lowers ackV and replays the tail.
    {
        const std::string e1 = "J,q1,s1,Start,E1";
        const std::string e2 = "J,q1,s2,Start,E2";
        const std::string e3 = "J,q1,s3,Start,E3";
        const std::string e4 = "J,q1,s4,Start,E4";
        const std::string e5 = "J,q1,s5,Start,E5";
        const std::string e6 = "J,q1,s6,Start,E6";

        initUnit("same_epoch_lower_kh", "client");
        Wd.loadedKh = 4;
        Wd.loadedGen = 1;
        Wd.saveAp = {{e1, 1}, {e2, 1}, {e3, 1}, {e4, 1}};

        s2m_evstream::Host h;
        h.reset(5, 4);
        h.sync_from_log({e1, e2, e3, e4, e5, e6}, 5);
        h.on_join(0);
        driveHostToClient(h, 6);
        chk(h.ackV[0] == 6 && digest_applied() == hostLogDigest(h),
            "same-epoch lower kh: initial stream settles with matching digest");

        // Client reloads an older save (kh=2) while host stays on epoch 5.
        Wd.saveAp = {{e1, 1}, {e2, 1}};
        Wd.pw = 200;
        Wd.loadedKh = 2;
        Wd.loadedGen = 2;
        const std::string reseedEa = out_ea();
        chk(reseedEa == "#EA:0,2", "same-epoch lower kh: client emits epoch 0 reseed cursor");
        h.on_ack(0, std::string_view(reseedEa).substr(4));
        chk(h.ackV[0] == 2, "same-epoch lower kh: host lowers ackV immediately on epoch 0 ack");
        driveHostToClient(h, 6);
        chk(QS.evBase == 2 && h.ackV[0] == 6 && QS.ap[e3] == 1 && QS.ap[e6] == 1,
            "same-epoch lower kh: host replays 3..6 and reconverges ackV");
        chk(digest_applied() == hostLogDigest(h), "same-epoch lower kh: quest digest matches host after replay");
    }

    // 6. Wired same-epoch reload to the exact same kh: bumped load generation forces reseed and replays tail.
    {
        const std::string e1 = "J,q1,s1,Start,E1";
        const std::string e2 = "J,q1,s2,Start,E2";
        const std::string e3 = "J,q1,s3,Start,E3";
        const std::string e4 = "J,q1,s4,Start,E4";

        initUnit("same_epoch_same_kh", "client");
        Wd.loadedKh = 2;
        Wd.loadedGen = 1;
        Wd.saveAp = {{e1, 1}, {e2, 1}};

        s2m_evstream::Host h;
        h.reset(5, 2);
        h.sync_from_log({e1, e2, e3, e4}, 5);
        h.on_join(0);
        driveHostToClient(h, 6);
        chk(h.ackV[0] == 4 && digest_applied() == hostLogDigest(h),
            "same-kh reload: initial stream settles at 4 with matching digest");

        // Client reloads the same kh=2 save (new pawn resets Q.ap, load generation bumps 1 -> 2).
        Wd.saveAp = {{e1, 1}, {e2, 1}};
        Wd.pw = 200;
        Wd.loadedKh = 2;
        Wd.loadedGen = 2;
        const std::string reseedEa = out_ea();
        chk(reseedEa == "#EA:0,2", "same-kh reload: generation bump triggers epoch 0 reseed");
        h.on_ack(0, std::string_view(reseedEa).substr(4));
        chk(h.ackV[0] == 2, "same-kh reload: host lowers ackV to 2 on epoch 0 ack");
        driveHostToClient(h, 6);
        chk(QS.ap[e3] == 1 && QS.ap[e4] == 1 && h.ackV[0] == 4,
            "same-kh reload: host replays 3..4 instead of skipping them");
        chk(digest_applied() == hostLogDigest(h), "same-kh reload: quest digest matches host after replay");
    }

    // 7. Stream diagnostic logging: client seed/wait/epoch/ack/apply and host join/sync/trunc/ack_seed/ack_foreign.
    {
        auto countLog = [&](const std::string &sub) {
            int n = 0;
            for (const auto &e : Wd.unitLogs)
                if (e.second.find(sub) != std::string::npos)
                    ++n;
            return n;
        };
        auto hasWarnLog = [&](const std::string &sub) {
            for (const auto &e : Wd.unitLogs)
                if (e.first == nola::LogLevel::Warn && e.second.find(sub) != std::string::npos)
                    return true;
            return false;
        };

        // Client wait throttling, fallback0 Warn, seed, reseed, epoch, ack, and apply counters (including skipped).
        initUnit("diag_client", "client");
        Wd.pw = 0;
        Wd.loadedKh = -1;
        Wd.loadedGen = 0;
        Wd.t = 10.0;
        tick100();
        chk(countLog("quest.ev_wait why=pawn held_s=0") == 1, "diag client: logs initial pawn wait once");
        Wd.t = 20.0;
        tick100();
        chk(countLog("quest.ev_wait why=pawn") == 1, "diag client: suppresses repeated pawn wait within 30 s");
        Wd.t = 40.0;
        tick100();
        chk(countLog("quest.ev_wait why=pawn held_s=30") == 1, "diag client: repeats wait after 30 s");
        Wd.pw = 100;
        Wd.lshold = true;
        Wd.t = 41.0;
        tick100();
        chk(countLog("quest.ev_wait why=lshold held_s=0") == 1, "diag client: logs transition to lshold wait");
        Wd.lshold = false;
        Wd.t = 42.0;
        tick100();
        chk(hasWarnLog("quest.ev_seed act=fallback0 kh=0 prev=-1 loaded_kh=-1"),
            "diag client: fallback0 logs at Warn level");
        chk(out_ea() == "#EA:0,0" && countLog("quest.ev_ack epoch=0 acked=0 first=1") == 1,
            "diag client: first ack after fallback0 logs once with first=1");
        out_ea();
        chk(countLog("quest.ev_ack ") == 1, "diag client: steady-state eaOut emits no duplicate ack log");

        // Reseed to stamped kh=2, ingest epoch 5 with 1 covered, 1 applied, 1 skipped (Z), 1 failed (aa=false).
        Wd.loadedKh = 2;
        Wd.loadedGen = 1;
        Wd.saveAp = {{"J,q1,s1,Start,E1", 1}, {"J,q1,s2,Start,E2", 1}};
        Wd.pw = 200;
        Wd.t = 43.0;
        tick100();
        chk(countLog("quest.ev_seed act=reseed kh=2 prev=0 loaded_kh=2") == 1,
            "diag client: reseed logs act=reseed at Info");
        chk(out_ea() == "#EA:0,2" && countLog("quest.ev_ack epoch=0 acked=2 first=1") == 1,
            "diag client: reseed triggers new first=1 ack log");

        // Ingest epoch 5: seq 3 applies (r=1), seq 4 skips silently (Z -> r=-1), seq 5 covered (pre-marked), seq 6
        // fails (aa=false -> r=0).
        env.applied(); // latch pawn 200 before pre-marking seq 5 as already applied in epoch 5
        QS.evAppliedEp = 5;
        QS.evApplied.insert(5);
        Wd.parts["EV"] = "5,2;3:J,q1,s3,Start,E3|4:Z,skip_node|5:J,q1,s5,Start,E5";
        Wd.t = 44.0;
        tick100();
        chk(countLog("quest.ev_epoch first=1 from=0 to=5 skh=2 next_before=3 next_after=3 base=2 seeded_kh=2 buf=3") ==
                1,
            "diag client: logs first epoch transition");
        out_ea();
        chk(countLog("quest.ev_ack epoch=5 acked=5 first=0") == 1, "diag client: epoch change logs ack with first=0");
        Wd.aa = false;
        Wd.parts["EV"] = "5,2;6:J,q1,s6,Start,E6";
        Wd.t = 45.0;
        tick100();
        Wd.parts.erase("EV");
        Wd.t = 105.0; // >60 s window while idle (EV part empty) must still flush quest.ev_apply
        tick100();
        chk(countLog("quest.ev_apply epoch=5 applied=1 skipped=1 covered=1 failed=1 first_seq=3 last_seq=6") == 1,
            "diag client: idle 60 s timer flushes applied/skipped/covered/failed breakdown");

        // Host diagnostics: join, sync (silent on pure append), ack_seed (no repeat spam), ack_foreign (deduped),
        // trunc.
        initUnit("diag_host", "host");
        {
            std::ofstream f(BR / "quest_log.txt", std::ios::binary | std::ios::trunc);
            f << "10.0\tJ,q1,s1,Start,N1\n120.0\tJ,q1,s2,Start,N2\n";
        }
        on_view_join(0);
        chk(countLog("quest.ev_host act=join view=0") == 1, "diag host: on_view_join logs join event");
        tick100();
        chk(countLog("quest.ev_host act=sync view=-1") == 1, "diag host: first sync logs once");
        const int syncBeforeAppend = countLog("quest.ev_host act=sync");
        Wd.gs = 50.0;
        console("s2q J q1 s3 Start L3");
        tick100();
        chk(countLog("quest.ev_host act=sync") == syncBeforeAppend, "diag host: pure append emits no sync log");
        Wd.parts["EA"] = "0,3";
        tick100();
        chk(countLog("quest.ev_host act=ack_seed view=0") == 1, "diag host: initial seed ack logs ack_seed");
        tick100();
        chk(countLog("quest.ev_host act=ack_seed view=0") == 1,
            "diag host: repeated epoch-0 ack at unchanged ackV does not spam");
        Wd.parts["EA"] = "9,1";
        tick100();
        tick100();
        chk(countLog("quest.ev_host act=ack_foreign view=0") == 1,
            "diag host: foreign epoch ack logs once per (client_ep, host_ep) pair");
        for (int hit = 0; hit < 3; ++hit)
        {
            Wd.gs = *Wd.gs + 1.0;
            for (int k = 0; k < 5; ++k)
                tick1000();
        }
        chk(countLog("quest.ev_host act=trunc view=-1") == 1 && countLog("kept=2 dropped=1") == 1,
            "diag host: questRollback logs trunc with kept and dropped counts");
    }

    // Shared-pickup pins: the mirror target never drops below the granted copies the peer still holds, and the
    // peer's own consumption releases them.
    {
        s2m_quest_share::Pins p;
        p.grant("Key", 1);
        p.grant("Key", 0);
        p.grant("Note", -2);
        chk(p.held("Key", 1) == 1 && p.held("Note", 5) == 0, "share pins: grants of one or more copies are held");
        chk(s2m_quest_share::mirror_target(0, p.held("Key", 1)) == 1,
            "share pins: a zero target is lifted to the granted copy");
        chk(s2m_quest_share::mirror_target(3, p.held("Key", 1)) == 3, "share pins: a higher target is left alone");
        chk(p.held("Key", 0) == 0, "share pins: a copy the peer no longer holds is not pinned");
        for (int pass = 0; pass < 5; ++pass)
            p.follow("Key", 1);
        chk(p.held("Key", 1) == 1, "share pins: unchanged holdings keep the pin across passes");
        p.grant("Key", 2);
        p.follow("Key", 2);
        chk(p.held("Key", 9) == 2, "share pins: the pin follows a partial local use down");
        p.follow("Key", 0);
        chk(p.held("Key", 1) == 0 && s2m_quest_share::mirror_target(0, p.held("Key", 1)) == 0,
            "share pins: local consumption releases the pin so a later removal applies");
    }

    // A rebuilt inventory releases pins for copies used meanwhile, so a later re-give cannot revive them; a guest
    // claims only copies beyond the pinned ones the host no longer holds.
    {
        s2m_quest_share::Pins p;
        p.grant("Key", 1);
        p.grant("Note", 2);
        p.grant("Pda", 1);
        const std::map<std::string, long long> now = {{"Note", 1}, {"Pda", 1}};
        p.rebase(now);
        chk(p.held("Key", 1) == 0, "share pins: rebase drops a pin whose copy was used during the wait");
        p.follow("Key", 1);
        chk(p.held("Key", 1) == 0, "share pins: a re-give after rebase does not revive the pin");
        chk(p.held("Note", 9) == 1 && p.held("Pda", 9) == 1, "share pins: rebase caps pins at the fresh counts");
        chk(s2m_quest_share::claim_count(2, 1, 0) == 1, "share claim: a second pickup claims one, not the spent copy");
        chk(s2m_quest_share::claim_count(1, 1, 0) == 0, "share claim: the pinned copy alone claims nothing");
        chk(s2m_quest_share::claim_count(2, 1, 1) == 2, "share claim: a copy the host still holds claims as before");
        chk(s2m_quest_share::claim_count(3, 0, 0) == 3, "share claim: unpinned items claim in full");
    }

    // 8. DLL hot reload on a client: the #EV cursor survives the reload, and a reload that kept none resumes at the
    // host's save point instead of replaying the whole quest log.
    {
        // Sets the reload generation for the test and puts the process environment back afterwards.
        struct HotEnv
        {
            std::string saved[5];
            static const char *name(size_t i)
            {
                static constexpr const char *kNames[] = {"GEN", "EVC", "QI", "QIX", "RW"};
                return kNames[i];
            }
            HotEnv()
            {
                for (size_t i = 0; i < 5; ++i)
                {
                    saved[i] = x0::hot::logic::env_get(x0::hot::logic::env_name(name(i)));
                    put(name(i), "");
                }
            }
            ~HotEnv()
            {
                for (size_t i = 0; i < 5; ++i)
                    put(name(i), saved[i]);
            }
            static void put(const char *key, const std::string &v)
            {
                ::SetEnvironmentVariableA(x0::hot::logic::env_name(key).c_str(), v.empty() ? nullptr : v.c_str());
            }
            void gen_is(long long g) const
            {
                put("GEN", g > 0 ? std::to_string(g) : std::string());
            }
        } hot;
        auto countLog = [&](const std::string &sub) {
            int n = 0;
            for (const auto &e : Wd.unitLogs)
                if (e.second.find(sub) != std::string::npos)
                    ++n;
            return n;
        };
        const std::string e43 = "J,q1,s43,Start,E43";
        const std::string e44 = "J,q1,s44,Start,E44";
        const std::string evBody = "5,42;43:" + e43 + "|44:" + e44;

        // The old DLL seeds at the host save kh 42, takes epoch 5, delivers 43 and 44, then flushes at reload.
        hot.gen_is(1);
        initUnit("hot_evc_before", "client");
        Wd.loadedKh = 42;
        Wd.loadedGen = 3;
        tick100();
        Wd.parts["EV"] = evBody;
        tick100();
        tick100();
        chk(out_ea() == "#EA:5,44" && QS.evBase == 42, "hot evc: the old DLL stands at epoch 5, delivered through 44");
        s2m_quest_hot_flush();

        // The new DLL starts empty (no loaded kh yet) and the host keeps sending the same stream.
        hot.gen_is(2);
        initUnit("hot_evc_after", "client");
        Wd.hotResume = true;
        Wd.parts["EV"] = evBody;
        tick100();
        tick100();
        chk(countLog("quest.hot_in name=EVC epoch=5 next=45 seeded_kh=42 gen=3 base=42") == 1,
            "hot evc: the cursor kept across the reload is restored");
        chk(countLog("quest.ev_seed") == 0, "hot evc: a restored cursor never reseeds, not even from 0");
        chk(out_ea() == "#EA:5,44" && QS.evBase == 42, "hot evc: epoch, next seq and evBase come back unchanged");
        chk(QS.ap.count(e43) == 0 && QS.ap.count(e44) == 0, "hot evc: the host's delivered events are not replayed");
        Wd.parts["EV"] = "5,42;43:" + e43 + "|44:" + e44 + "|45:J,q1,s45,Start,E45";
        tick100();
        tick100();
        chk(QS.ap.count("J,q1,s45,Start,E45") == 1 && out_ea() == "#EA:5,45",
            "hot evc: the stream carries on at the next new event");

        // A reload that kept no cursor and had no loaded kh: the first #EV moves the cursor to the host's save point.
        hot.gen_is(2);
        const std::string e1 = "J,q1,s1,Start,E1";
        const std::string e2 = "J,q1,s2,Start,E2";
        const std::string e3 = "J,q1,s3,Start,E3";
        const std::string e4 = "J,q1,s4,Start,E4";
        const std::string headBody = "7,3;1:" + e1 + "|2:" + e2 + "|3:" + e3 + "|4:" + e4;
        initUnit("hot_head", "client");
        Wd.hotResume = true;
        Wd.parts["EV"] = headBody;
        tick100();
        tick100();
        chk(countLog("quest.ev_seed act=fallback0") == 1, "hot head: the reloaded client seeds from 0 first");
        chk(countLog("quest.ev_seed act=hot_head kh=3 epoch=7") == 1,
            "hot head: the first #EV moves the cursor to the host's save kh");
        chk(QS.ap.count(e1) == 0 && QS.ap.count(e2) == 0 && QS.ap.count(e3) == 0 && QS.ap[e4] == 1,
            "hot head: only the events after the save kh apply, the history is not replayed");
        chk(out_ea() == "#EA:7,4" && QS.evBase == 3, "hot head: acks past the save point and rebases evBase to it");
        // Same stream, but a first launch (no reload generation): the cursor stays at 0 and the log replays.
        hot.gen_is(0);
        initUnit("hot_head_cold", "client");
        Wd.parts["EV"] = headBody;
        tick100();
        tick100();
        chk(countLog("quest.ev_seed act=hot_head") == 0 && QS.ap[e1] == 1 && QS.ap[e4] == 1,
            "hot head: without a reload generation the join path is unchanged");

        // A reload that does not resume an active client session drops what the old DLL kept and seeds cold.
        hot.gen_is(1);
        initUnit("hot_drop_before", "client");
        Wd.loadedKh = 42;
        Wd.loadedGen = 3;
        tick100();
        Wd.parts["EV"] = evBody;
        tick100();
        tick100();
        s2m_quest_hot_flush();
        hot.gen_is(2);
        initUnit("hot_drop_after", "client");
        Wd.hotResume = false;
        Wd.parts["EV"] = evBody;
        tick100();
        tick100();
        chk(countLog("quest.hot_in name=EVC") == 0 && x0::hot::logic::env_get(x0::hot::logic::env_name("EVC")).empty(),
            "hot drop: a kept cursor is discarded when the reload does not resume a client session");
        chk(countLog("quest.ev_seed act=fallback0") == 1 && countLog("quest.ev_seed act=hot_head") == 0 &&
                out_ea() == "#EA:5,0",
            "hot drop: the client seeds cold and does not jump to the host's save point");

        // After a resume took its cursor, a later join in the same process never reuses a stale one.
        hot.gen_is(1);
        initUnit("hot_once_before", "client");
        Wd.loadedKh = 42;
        Wd.loadedGen = 3;
        tick100();
        Wd.parts["EV"] = evBody;
        tick100();
        tick100();
        s2m_quest_hot_flush();
        hot.gen_is(2);
        initUnit("hot_once_after", "client");
        Wd.hotResume = true;
        Wd.parts["EV"] = evBody;
        tick100();
        tick100();
        chk(countLog("quest.hot_in name=EVC") == 1, "hot once: the resume restores the kept cursor");
        hot.gen_is(1);
        x0::hot::logic::keep("EVC", "9,900,900,9,900,900");
        hot.gen_is(2);
        role_changed();
        Wd.parts.erase("EV");
        Wd.loadedKh = 100;
        Wd.loadedGen = 4;
        tick100();
        chk(countLog("quest.hot_in name=EVC") == 1 && countLog("quest.ev_seed act=seed kh=100") == 1 &&
                out_ea() == "#EA:0,100",
            "hot once: a new join after the resume seeds from its own loaded kh, not from a stale cursor");
        HotEnv::put("EVC", "");

        // The jump to the host's save point serves the resume's first seed only.
        hot.gen_is(2);
        initUnit("hot_head_once", "client");
        Wd.hotResume = true;
        Wd.parts["EV"] = headBody;
        tick100();
        tick100();
        chk(countLog("quest.ev_seed act=hot_head") == 1 && QS.ap.count(e1) == 0,
            "hot head once: the resume's first seed jumps to the save point");
        role_changed();
        Wd.parts["EV"] = headBody;
        tick100();
        tick100();
        chk(countLog("quest.ev_seed act=fallback0") == 2 && countLog("quest.ev_seed act=hot_head") == 1 &&
                QS.ap[e1] == 1,
            "hot head once: a later fallback seed in the same process replays from the start");
    }

    fs::remove_all(base, ec);
    std::printf("QUEST UNIT %s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && std::string(argv[1]) == "--unit")
        return runUnitTests();
    if (argc < 5)
    {
        std::cerr << "usage: test_quest <scen> <root> <data> <loot>\n";
        return 2;
    }
    fs::path root = argv[2];
    BR = root / "B";
    DATA = argv[3];
    {
        bool ok;
        std::string l = rd(argv[4], ok);
        std::stringstream ss(l);
        std::string ln;
        while (std::getline(ss, ln))
        {
            if (!ln.empty() && ln.back() == '\r')
                ln.pop_back();
            if (!ln.empty())
                LOOT.push_back(ln);
        }
    }
    static FakeEnv env;
    bind(&env);
    reset();
    std::ifstream sf(argv[1], std::ios::binary);
    std::string line;
    while (std::getline(sf, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        emit("CMD " + line);
        size_t sp = line.find(' ');
        std::string c = line.substr(0, sp), r = sp == std::string::npos ? std::string() : line.substr(sp + 1);
        std::vector<std::string> a;
        {
            std::stringstream ss(r);
            std::string w;
            while (ss >> w)
                a.push_back(w);
        }
        auto rest1 = [&]() {
            size_t p = r.find(' ');
            return p == std::string::npos ? std::string() : r.substr(p + 1);
        };
        auto I = [&](size_t i) { return static_cast<Id>(std::atoll(a[i].c_str())); };
        if (c == "role")
            Wd.role = a[0];
        else if (c == "flag")
            Wd.flags[a[0]] = fmtnum(std::atof(a[1].c_str()));
        else if (c == "lang")
            nola_text::force(a[0] == "pt"   ? nola_text::Lang::pt
                             : a[0] == "es" ? nola_text::Lang::es
                                            : nola_text::Lang::en);
        else if (c == "flags")
            Wd.flags[a[0]] = a.size() > 1 ? a[1] : std::string();
        else if (c == "noflag")
            Wd.flags.erase(a[0]);
        else if (c == "t")
            Wd.t = std::atof(a[0].c_str());
        else if (c == "pawn")
            Wd.pw = I(0);
        else if (c == "muted")
            Wd.muted.insert(a[0]);
        else if (c == "unmuted")
            Wd.muted.erase(a[0]);
        else if (c == "mq")
            Wd.mqSids.insert(a[0]);
        else if (c == "inv")
        {
            int n = std::atoi(a[1].c_str());
            if (n > 0)
                Wd.inv[Wd.pw][a[0]] = n;
            else
                Wd.inv[Wd.pw].erase(a[0]);
        }
        else if (c == "natinv")
            Wd.natInv = a[0] != "0";
        else if (c == "livequest")
            Wd.liveQ.push_back(a[0]);
        else if (c == "pin")
            Wd.pins.grant(a[0], std::atoi(a[1].c_str()));
        else if (c == "pinfollow")
            Wd.pins.follow(a[0], Wd.inv[Wd.pw].count(a[0]) ? Wd.inv[Wd.pw][a[0]] : 0);
        else if (c == "invq")
            emit("INV " + a[0] + " " + std::to_string(Wd.inv[Wd.pw].count(a[0]) ? Wd.inv[Wd.pw][a[0]] : 0));
        else if (c == "oinv")
        {
            int n = std::atoi(a[2].c_str());
            if (n > 0)
                Wd.inv[I(0)][a[1]] = n;
            else
                Wd.inv[I(0)].erase(a[1]);
        }
        else if (c == "money")
            Wd.cash = std::atof(a[0].c_str());
        else if (c == "pos")
            Wd.pos = {std::atof(a[0].c_str()), std::atof(a[1].c_str()), std::atof(a[2].c_str())};
        else if (c == "part")
            Wd.parts[a[0]] = unesc(rest1());
        else if (c == "nopart")
            Wd.parts.erase(a[0]);
        else if (c == "views")
            Wd.nviews = std::atoi(a[0].c_str());
        else if (c == "vpart")
        {
            int v = std::atoi(a[0].c_str());
            size_t p1 = r.find(' ');
            size_t p2 = p1 == std::string::npos ? std::string::npos : r.find(' ', p1 + 1);
            std::string val = p2 == std::string::npos ? std::string() : unesc(r.substr(p2 + 1));
            if (v == 0)
                Wd.parts[a[1]] = val;
            else
                Wd.vparts[v][a[1]] = val;
        }
        else if (c == "vnopart")
        {
            int v = std::atoi(a[0].c_str());
            if (v == 0)
                Wd.parts.erase(a[1]);
            else
                Wd.vparts[v].erase(a[1]);
        }
        else if (c == "vpos")
        {
            int v = std::atoi(a[0].c_str());
            if (a[1] == "none")
                Wd.vpos.erase(v);
            else
                Wd.vpos[v] = {std::atof(a[1].c_str()), std::atof(a[2].c_str()), std::atof(a[3].c_str())};
        }
        else if (c == "vpeer")
        {
            int v = std::atoi(a[0].c_str());
            int st = a[1] == "up" ? 1 : a[1] == "silent" ? 2 : 0;
            int ss = std::atoi(a[2].c_str());
            bool lp = a.size() > 3 && a[3] == "1";
            if (v == 0)
            {
                Wd.peerState = st;
                Wd.sessions = ss;
                Wd.loopback = lp;
            }
            else
            {
                Wd.vstate[v] = st;
                Wd.vsess[v] = ss;
                Wd.vloop[v] = lp;
            }
        }
        else if (c == "vout")
        {
            for (int v = 0; v < Wd.nviews; ++v)
                emit("VOUT " + std::to_string(v) + " QD=" + out_qd_v(v) + " S=" + out_s_v(v));
        }
        else if (c == "vrun")
        {
            int n = std::atoi(a[0].c_str());
            for (int i = 0; i < n; ++i)
            {
                for (int k = 0; k < 10; ++k)
                {
                    tick100();
                    Wd.t = Wd.t + 0.1;
                }
                tick1000();
                emit("OUT " + out_qn() + out_w() + out_j() + out_b() + out_qi());
                for (int v = 0; v < Wd.nviews; ++v)
                    emit("VOUT " + std::to_string(v) + " QD=" + out_qd_v(v) + " S=" + out_s_v(v));
            }
        }
        else if (c == "epoch")
            Wd.epoch = std::strtoull(a[0].c_str(), nullptr, 10);
        else if (c == "worldheld")
            Wd.worldHeld = a[0] != "0";
        else if (c == "peer")
        {
            Wd.peerState = a[0] == "up" ? 1 : a[0] == "silent" ? 2 : 0;
            Wd.sessions = std::atoi(a[1].c_str());
            Wd.loopback = a.size() > 2 && a[2] == "1";
        }
        else if (c == "gs")
        {
            if (a[0] == "none")
                Wd.gs.reset();
            else
                Wd.gs = std::atof(a[0].c_str());
        }
        else if (c == "aa")
            Wd.aa = a[0] != "0";
        else if (c == "trigcode")
            for (auto &x : a)
                Wd.trigCodes.push_back(std::atoi(x.c_str()));
        else if (c == "trigclear")
            Wd.trigCodes.clear();
        else if (c == "aafail")
            Wd.aaFail = a[0] != "0";
        else if (c == "dk")
            Wd.dk = a[0] != "0";
        else if (c == "rk")
            Wd.rk = a[0] != "0";
        else if (c == "loadok")
            Wd.loadOk = a[0] != "0";
        else if (c == "lead")
            Wd.lead = a[0];
        else if (c == "hostdlg")
            Wd.hostDlg = a[0] != "0";
        else if (c == "dlgview")
        {
            Wd.dlgViews.clear();
            for (auto &w : a)
                if (w.size() == 2)
                    Wd.dlgViews.emplace_back(w[0] == '1', w[1] == '1');
        }
        else if (c == "busy")
            Wd.busy = a.empty() || a[0] == "-" ? std::string() : a[0];
        else if (c == "qf")
            emit("QF " + out_qf());
        else if (c == "qb")
            emit("QB " + out_qb());
        else if (c == "qnc")
            emit("QNC " + out_qnc());
        else if (c == "qbact")
            for (auto &x : a)
                Wd.qbAct.insert(x);
        else if (c == "qbnoact")
            for (auto &x : a)
                Wd.qbAct.erase(x);
        else if (c == "qberr")
            Wd.qbErr = a[0] != "0";
        else if (c == "dlg")
        {
            Wd.dlgAns.clear();
            for (auto &x : a)
                if (x != "-")
                    Wd.dlgAns.insert(x);
        }
        else if (c == "fire")
        {
            std::string sub;
            int k = qb_fire(a[0], a[1] == "-" ? std::string() : a[1], a[2] == "fin", sub);
            emit("RET fire " + std::to_string(k) + " " + (sub.empty() ? std::string("-") : sub));
        }
        else if (c == "answer")
            emit("RET answer " + tfs(qb_answer(a[0])));
        else if (c == "status")
            emit("STATUS " + status());
        else if (c == "deny")
            Wd.deny = a[0] != "0";
        else if (c == "settled")
            Wd.settled = a[0] != "0";
        else if (c == "joinp")
            Wd.joinp = a[0] != "0";
        else if (c == "vrestore")
            Wd.vaultRestore = a[0] != "0";
        else if (c == "loadedkh")
        {
            Wd.loadedKh = std::atoi(a[0].c_str());
            Wd.loadedGen = std::strtoull(a[1].c_str(), nullptr, 10);
        }
        else if (c == "hotresume")
            Wd.hotResume = a[0] != "0";
        else if (c == "schema")
            Wd.pakSchema = std::atoi(a[0].c_str());
        else if (c == "n7stage")
            Wd.n7stage = a[0];
        else if (c == "followto")
            Wd.followTo = a[0] == "-" ? std::string() : a[0];
        else if (c == "n7follow")
            Wd.n7ok = a[0] != "defer";
        else if (c == "lshold")
            Wd.lshold = a[0] != "0";
        else if (c == "dead")
            Wd.dead = a[0] != "0";
        else if (c == "keyd")
            Wd.keyd = a[0] != "0";
        else if (c == "invopen")
            Wd.invOpen = a[0] != "0";
        else if (c == "hover")
            Wd.hv = I(0);
        else if (c == "inter")
            Wd.inter = I(0);
        else if (c == "press")
            key_d_pressed();
        else if (c == "file")
        {
            std::ofstream f(BR / a[0], std::ios::binary | std::ios::trunc);
            f << unesc(rest1());
        }
        else if (c == "showfile")
        {
            bool ok;
            std::string body = rd(BR / a[0], ok);
            for (char &ch : body)
                if (ch == '\n' || ch == '\r')
                    ch = '|';
            emit("FILE " + a[0] + " " + (ok ? body : std::string("<none>")));
        }
        // A DLL hot reload keeps state in process environment variables (x0::hot::logic): set the reload generation,
        // stash a value the way the old DLL would have, or run the old DLL's flush.
        else if (c == "hotgen")
            ::SetEnvironmentVariableA(x0::hot::logic::env_name("GEN").c_str(), a[0] == "0" ? nullptr : a[0].c_str());
        else if (c == "hotkeep")
            x0::hot::logic::keep(a[0].c_str(), unesc(rest1()));
        else if (c == "hotflush")
            s2m_quest_hot_flush();
        else if (c == "s2q")
            console(line);
        else if (c == "apply")
            emit(retApplied(quest_apply_ev(a[0], false)));
        else if (c == "applylive")
        {
            std::vector<std::string> f;
            size_t p = 0;
            while (p <= a[0].size())
            {
                size_t q = a[0].find(',', p);
                f.push_back(a[0].substr(p, q == std::string::npos ? std::string::npos : q - p));
                if (q == std::string::npos)
                    break;
                p = q + 1;
            }
            auto at = [&](size_t i) -> std::optional<std::string> {
                if (i < f.size())
                    return f[i];
                return std::nullopt;
            };
            std::string k = f.empty() ? std::string() : f[0];
            if (k == "N" || k == "W" || k == "X" || k == "R" || k == "V" || k == "H")
                emit(retApplied(quest_apply(k, std::nullopt, std::nullopt, std::nullopt, at(1), true)));
            else
                emit(retApplied(quest_apply(k, at(1), at(2), at(3), at(4), true)));
        }
        else if (c == "reset")
            reset();
        else if (c == "ishost")
            emit("RET " + tfs(qi_host_keep(a[0], Wd.pw)));
        else if (c == "corpse")
            emit("RET " + tfs(qi_corpse(I(0), a[1])));
        else if (c == "fin")
            quest_finished(a[0]);
        else if (c == "out")
            emit("OUT " + outs());
        else if (c == "tick")
            tick100();
        else if (c == "ticks")
        {
            int n = std::atoi(a[0].c_str());
            double dt = std::atof(a[1].c_str());
            for (int i = 0; i < n; ++i)
            {
                tick100();
                Wd.t = Wd.t + dt;
            }
        }
        else if (c == "tick1k")
            tick1000();
        else if (c == "run")
        {
            int n = std::atoi(a[0].c_str());
            for (int i = 0; i < n; ++i)
            {
                for (int k = 0; k < 10; ++k)
                {
                    tick100();
                    Wd.t = Wd.t + 0.1;
                }
                tick1000();
                emit("OUT " + outs());
            }
        }
        else
        {
            std::cerr << "unknown command " << c << "\n";
            return 3;
        }
    }
    std::ofstream o(root / "run.log", std::ios::binary | std::ios::trunc);
    for (auto &s : OUTL)
        o << s << "\n";
    return 0;
}
