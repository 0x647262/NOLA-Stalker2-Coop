#include "s2x_int.h"
#include "s2x_overlay_logic.h"
#include "s2x_modsub.h"
#include "s2x_hot.h"
#include "s2m_oodle.h"
#include "s2m_csave_logic.h"
#include "s2m_bodies_logic.h"
#include "nola_fs.h"
#include "s2m_vault.h"
#include "tables_check.h"
#include "nola_diag.h"
#include "nola_hash.h"
#include "nola_parse.h"
#include "nola_tlv.h"
#include "nola_x1.h"
#include "nola_zlib.h"
#include "nola_seh.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace x0;
using namespace x0::in;

static int g_fail = 0, g_pass = 0;
static std::vector<std::string> g_log;

static void check(bool ok, const std::string &what)
{
    if (ok)
        ++g_pass;
    else
    {
        ++g_fail;
        std::printf("FAIL %s\n", what.c_str());
    }
}
static bool has_log(const std::string &sub)
{
    for (auto &l : g_log)
        if (l.find(sub) != std::string::npos)
            return true;
    return false;
}
static std::string slurp(const char *p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
static std::wstring tmpdir()
{
    wchar_t b[MAX_PATH];
    GetTempPathW(MAX_PATH, b);
    std::wstring d = std::wstring(b) + L"s2x_test_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}
static const char *kind(const Val &v)
{
    return v.k == Val::i ? "i" : v.k == Val::f ? "f" : v.k == Val::s ? "s" : "n";
}

static int mode_defaults()
{
    Flags F;
    std::vector<std::string> logs;
    load_default_tables(F, &logs);
    std::vector<std::string> ks;
    for (auto &[k, e] : F.m)
        ks.push_back(k);
    std::sort(ks.begin(), ks.end());
    for (auto &k : ks)
    {
        auto &e = F.m[k];
        std::printf("%s\t%s\t%s\t%d\n", k.c_str(), kind(e.v), e.v.str().c_str(), e.lua_known ? 1 : 0);
    }
    return 0;
}

static int mode_flags(const char *path, bool all)
{
    Flags F;
    std::vector<std::string> logs;
    load_default_tables(F, &logs);
    logs.clear();
    F.apply_text(slurp(path), &logs, all);
    std::vector<std::string> ks;
    for (auto &[k, e] : F.m)
        ks.push_back(k);
    std::sort(ks.begin(), ks.end());
    for (auto &k : ks)
        std::printf("V\t%s\t%s\t%s\n", k.c_str(), kind(F.m[k].v), F.m[k].v.str().c_str());
    for (auto &l : logs)
        std::printf("L\t%s\n", l.c_str());
    return 0;
}

static int mode_num(const char *path)
{
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line))
    {
        if (line.empty())
            continue;
        Val v;
        if (lua_tonumber(line, v))
            std::printf("%s\t%s\t%s\n", line.c_str(), kind(v), v.str().c_str());
        else
            std::printf("%s\tn\tnil\n", line.c_str());
    }
    return 0;
}

static int mode_netrel(const char *path)
{
    std::ifstream f(path, std::ios::binary);
    std::string line;
    NetRel R[2];
    std::vector<std::string> logs[2];
    R[0].logs = &logs[0];
    R[1].logs = &logs[1];
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        auto c = split(line, '\t', true);
        while (c.size() < 8)
            c.push_back("");
        int s = c[0] == "B" ? 1 : 0;
        double t = std::strtod(c[2].c_str(), nullptr);
        bool haspid = c[3] != "-";
        std::string pid = c[3];
        bool ok = c[4] == "1";
        const std::string &nonce = c[5];
        std::string r;
        if (c[1] == "out")
            r = R[s].out(c[6], t, c[7], haspid ? &pid : nullptr, ok, nonce, 120, 40, 6, 300, false);
        else
            r = R[s].x1in(c[6], t, haspid ? &pid : nullptr, ok, nonce, 6, 300, false);
        std::printf("R\t%s\n", r.c_str());
        for (auto &l : logs[s])
            std::printf("L\t%s\n", l.c_str());
        logs[s].clear();
    }
    return 0;
}

static void t_flags_poll(const std::wstring &dir)
{
    std::wstring fp = dir + L"flags.txt";
    write_text(fp, "beacon=1\nnatnpc=1\nnatnpc=0\nzzunknown=3\nnatnpc=1\n", false);
    g_log.clear();
    flags_poll(0, true);
    check(fi("cpp_port", 0) == 1, "cpp_port default 1");
    check(fi("aggrop", -1) == 1 || flag("aggrop").k == Val::nil, "aggrop default");
    check(fi("natcover", 0) == 1, "natcover default 1");
    check(fi("sxjoin", 0) == 1 && fi("n7", 0) == 1 && fi("csave", 0) == 1 && fi("qsync", 0) == 1 &&
              fi("qrollback", 0) == 1 && fi("n7sv", 0) == 1,
          "M9 defaults 1");
    check(fi("cpp_net", -1) == 1 && fi("netfiles", -1) == 0, "net defaults");
    check(fi("natnpc", 0) == 1, "dup last wins");
    check(fi("coopsaves", 0) == 1 && fs("coopsavedir") == "SaveGamesNOLA", "coop saves defaults");
    check(flag("zzunknown").k == Val::nil, "key without a default ignored (Lua FL[k] == nil)");
    check(flag("hostcoopsave").k == Val::nil, "hostcoopsave retired from flags.tsv");
    check(flag("fpscap").k == Val::nil && flag("fpsenemy").k == Val::nil && flag("fpsver").k == Val::nil,
          "fpscap removed");
    check(fi("clmir", 0) == 1 && fi("dmgin", 0) == 1 && fi("repsync", 0) == 1 && fi("lead", 0) == 1 &&
              fi("playergod", 1) == 0 && fi("flightrec", 1) == 0 && fi("hotreload", 1) == 0 &&
              flag("luacmd").k == Val::nil,
          "default flags and safe-off dev tools");
    check(fi("offanim", 0) == 1 && fi("offvb", 0) == 1 && fi("b168off", 1) == 0, "M3 flag rows");
    check(fi("uiq", 0) == 1 && fi("uiqmax", 0) == 4, "U1 uiq flag rows");
    check(fd("uimaxlife", 0) == 120.0, "UM2 uimaxlife flag row");
    check(fi("wpkg", 0) == 1 && fi("wpkgwait", 0) == 180, "S1 wpkg flag rows");
    check(fi("wsplice", 0) == 1 && fi("wsplicewait", 0) == 120 && fi("wspos", 0) == 1 && fi("wstrip", 0) == 1,
          "S1 wsplice flag rows");
    check(fi("uitut", 0) == 1 && fi("uitutwait", 0) == 2, "UM1 uitut flag rows");
    check(fi("vaultmodsub", 0) == 1 &&
              fs("vaultmodsub_deny") == "PIR_ModWorldSubSystem_Main_C,PIR_ModWorldSubSystem_StashRework_C",
          "ZK modsub vault flags");
    check(fi("pupyawhold", 0) == 1 && flag("pupyawmax").k != Val::nil && flag("pupyawdone").k != Val::nil &&
              flag("pupyawt").k != Val::nil && fi("paidlee", 1) == 0,
          "AN1 pupyawhold flag rows");
    check(fi("paaimmv", 0) == 1, "AN1 paaimmv flag row");
    check(fi("paaimdef", 0) == 1 && flag("pafire").k == Val::nil && flag("pafireh").k == Val::nil,
          "HS1 paaimdef flag row, pafire gone");
    check(fi("pahrelax", 0) == 1 && fi("pahrsafe", 0) == 1, "HS2 pahrelax and pahrsafe flag rows");
    check(fi("pacwalk", 1) == 0 && fi("paladder", 0) == 1 && fi("paequip", 0) == 1 && flag("paeqt").k != Val::nil,
          "AN2 pacwalk paladder paequip paeqt flag rows");
    check(fi("parl", 0) == 1 && fi("paml", 0) == 1 && fi("pahl", 0) == 1 && fi("paia", 0) == 1 &&
              flag("pacwin").k != Val::nil && flag("pacmax").k != Val::nil && fd("pablendin", 0) == 0.2 &&
              fd("pablendout", 0) == 0.25 && fi("avuro", 0) == 1 && fi("pablendearly", 0) == 1,
          "AN3 action flag rows");
    check(fi("paix", 0) == 1, "IA1 interaction tap flag row");
    check(fi("padet", 0) == 1 && fs("padetsock") == "jnt_item" && flag("padetx").k != Val::nil &&
              flag("padetr").k != Val::nil,
          "SC1 padet flag rows");
    check(fi("palean", 0) == 1, "LN1 partner lean flag row");
    check(fi("palt", 0) == 1, "LT1 corpse loot tap flag row");
    check(fi("palthold", 0) == 1 && flag("palhmax").k != Val::nil && flag("palhstale").k != Val::nil &&
              flag("palhwalk").k != Val::nil && flag("palhwait").k != Val::nil && flag("palhgap").k != Val::nil,
          "ST6 container search hold flag rows");
    check(fi("pavt", 0) == 1, "VT1 vault action flag row");
    check(fi("pavtz", 0) == 1 && fd("pavtzup", 0) == 150 && fd("pavtzrate", 0) == 800 && fd("pavtzt", 0) == 0.4,
          "VH1 vault body lift flag rows");
    check(fd("pavtzscan", 0) == 250 && fd("pavtzmin", 0) == 25 && fd("pavtzr", 0) == 40 && fd("pavtzramp", 0) == 60 &&
              fd("pavtzm", 0) == 5,
          "VH2 vault arc lift flag rows");
    check(fi("clqsave", 0) == 1 && fd("clqwait", 0) == 12 && fd("clqconf", 0) == 2 && fi("lscrlf", 0) == 1,
          "CS1 client leave save flag rows");
    check(fi("paladclip", 0) == 1 && fd("paladv", 0) == 130 && fd("paladmin", 0) == 15 && fd("paladminr", 0) == 0.5 &&
              fd("paladmaxr", 0) == 2 && fd("paladlen", 0) == 0.5 && fd("paladtau", 0) == 0.2 &&
              fd("paladbi", 0) == 0.1 && fi("paladhide", 0) == 1,
          "LD1 ladder step clip flag rows");
    check(fi("tgtstill", 0) == 1, "AN2 tgtstill flag row");
    check(fi("downwatch", 0) == 1, "DV2 downwatch flag row");
    check(fi("reviveheal", 0) == 1, "RV1 reviveheal flag row");
    check(fi("idrop", 0) == 1, "DI1 idrop flag row");
    check(fi("meleesync", 0) == 1, "ML1 meleesync flag row");
    check(fi("ldstrip", 0) == 1, "PL1 ldstrip flag row");
    check(fi("lockbrk", 0) == 1, "PL1 lockbrk flag row");
    check(fi("npcvis", 0) == 1, "GH1 npcvis flag row");
    check(fi("corpsemc", 0) == 1, "BD1 corpsemc flag row");
    check(fi("natqg", 0) == 1, "ZK1 natqg flag row");
    check(fi("natfd", 0) == 1, "CB2 natfd flag row");
    check(fi("qdmir", 0) == 1 && fi("qdroll1", 0) == 1 && fi("trigjoin", 0) == 1,
          "QS1 qdmir qdroll1 trigjoin flag rows");
    check(fi("buildchk", 0) == 1, "GP1 buildchk flag row default 1");
    check(fi("contall", 0) == 1, "ST3 contall flag row");
    check(fi("cbusy", 0) == 1, "CB1 cbusy flag row");
    check(fi("cdeposit", 0) == 1, "CS1 cdeposit flag row");
    check(fi("cown", 0) == 1, "CS1 cown flag row");
    check(fi("istate", 0) == 1, "CS2 istate flag row");
    check(fi("pcompass", 0) == 1, "CP1 pcompass flag row");
    check(fi("pcompexpl", 0) == 1, "CP2 pcompexpl flag row");
    check(fi("maxclients", 0) == 4, "RL1 maxclients default 4 row");
    check(fi("qdrop", 0) == 1, "RL1 qdrop default row");
    {
        auto pl = parse_flags_text("netpeer=10.0.1.20,26.1.2.3,host-b:7799 # c\nnetlisten=7798\n");
        check(pl.size() == 2 && pl[0].v == "10.0.1.20,26.1.2.3,host-b:7799" && pl[1].v == "7798",
              "MI1 netpeer address list kept whole in flags.txt");
    }
    check(has_log("flags.dup key=natnpc lines=2:1,3:0,5:1 win=1"), "dup logged with line numbers");
    check(has_log("flags.summary clientalife="), "first load summary line");
    check(!has_log("flags.change key=natnpc"), "first load no per-key line");
    g_log.clear();
    write_text(fp, "beacon=0\nnatnpc=1\nhz=12.5\nclsid=Nola_RemoteTarget\n", false);
    flags_poll(10, true);
    check(has_log("flags.change key=beacon from=1 to=0 src=file"), "reload logs lua-known change");
    check(has_log("flags.change key=hz from=10 to=12.5 src=file"), "reload logs float change");
    check(flag("clsid").str() == "Nola_RemoteTarget", "string value keeps underscores");
    check(!has_log("flags.summary clientalife="), "no summary on reload");
    g_log.clear();
    flags_poll(20, true);
    check(!has_log("flags.change "), "no log without change");
    write_text(fp, "beacon=1\nnatnpc=1\nhostcoopsave=0\n", false);
    g_log.clear();
    flags_poll(35, true);
    check(has_log("flags.deprecated key=hostcoopsave action=ignored") && flag("hostcoopsave").k == Val::nil,
          "deprecated hostcoopsave logged once and ignored");
    g_log.clear();
    write_text(fp, "beacon=1\nnatnpc=1\nhostcoopsave=1\n", false);
    flags_poll(36, true);
    check(!has_log("flags.deprecated key=hostcoopsave"), "deprecated hostcoopsave only logged once");
    write_text(fp, "beacon=1\nnatnpc=1\n", false);
    flags_poll(37, true);
    check(fs("pahitslot") == "ContextualSlot" && flag("pahitslot").k == Val::s, "HIT7 pahitslot string default row");
    g_log.clear();
    write_text(fp, "beacon=1\nnatnpc=1\npahitslot=MainActionSlot\n", false);
    flags_poll(32, true);
    check(fs("pahitslot") == "MainActionSlot" &&
              has_log("flags.change key=pahitslot from=ContextualSlot to=MainActionSlot src=file"),
          "HIT7 pahitslot live-read from flags.txt");
    g_log.clear();
    write_text(fp, "beacon=1\nnatnpc=1\npahitslot=ContextualSlot\n", false);
    flags_poll(34, true);
    check(fs("pahitslot") == "ContextualSlot" &&
              has_log("flags.change key=pahitslot from=MainActionSlot to=ContextualSlot src=file"),
          "HIT7 pahitslot live-read back");
    check(Flag{"paadd"}.i() == 1 && fs("paaddslot") == "ContextualSlot" && Flag{"paaddbi"}.d() == 0.2 &&
              Flag{"paaddbo"}.d() == 0.25,
          "RL1 additive action layer default rows");
    check(Flag{"pawrl"}.i() == 1 && Flag{"pawrlchr"}.i() == 1 && Flag{"pawrlhold"}.i() == 1 && Flag{"pwskel"}.i() == 1,
          "RL2 weapon reload clip default rows");
    // N1: unchanged flags.txt does not re-read after 5s, and external hc_hook prevents hostcfg flapping
    {
        write_text(fp, "beacon=1\ndifficulty=Hard\n", false);
        flags_poll(50, true);
        check(fs("difficulty") == "Hard", "N1 difficulty loaded from flags.txt");
        // Simulate Session::hcAdopt setting live difficulty=Easy while saving own=Hard
        std::string extKey = "difficulty";
        Val extOwn = Val::S("Hard");
        bool extOn = true;
        int cbFires = 0;
        on_flag(Mod::x0, "difficulty", [&](const std::string &, const Val &, const Val &) { ++cbFires; });
        flags_set_hc_hook({[&](const std::string &k, Val &out) -> bool {
                               if (!extOn || k != extKey)
                                   return false;
                               out = extOwn;
                               return true;
                           },
                           [&](const std::string &k, const Val &nv) {
                               if (extOn && k == extKey)
                                   extOwn = nv;
                           }});
        fset("difficulty", Val::S("Easy"), "hostcfg");
        cbFires = 0;
        g_log.clear();
        // Poll 10s later with unchanged file: must not re-read or flap
        flags_poll(60, false);
        check(fs("difficulty") == "Easy" && cbFires == 0 && !has_log("flags.change key=difficulty"),
              "N1 unchanged file after 10s does not flap");
        // Force reload with same file: external hc_hook must keep live=Easy and not bounce
        flags_poll(61, true);
        check(fs("difficulty") == "Easy" && cbFires == 0 && extOwn.str() == "Hard",
              "N1 forced reload skips live overwrite of session-adopted key");
        // Edit file mid-session: updates saved own without bouncing live Easy
        write_text(fp, "beacon=1\ndifficulty=Stalker\n", false);
        flags_poll(63, true);
        check(fs("difficulty") == "Easy" && cbFires == 0 && extOwn.str() == "Stalker",
              "N1 mid-session edit updates hc_own without flapping live value");
        flags_set_hc_hook({});
        fset("difficulty", Val::S("Medium"), "test_reset");
        write_text(fp, "beacon=1\nnatnpc=1\n", false);
        flags_poll(65, true);
    }
}

static void t_role(const std::wstring &dir)
{
    std::wstring fp = dir + L"flags.txt";
    write_text(fp, "beacon=1\nrelfoe=1\n", false);
    flags_poll(40, true);
    static int cbs = 0;
    static std::string cbTo;
    on_role(Mod::x0, [](const std::string &, const std::string &to) {
        ++cbs;
        cbTo = to;
    });
    check(role() == "host" && boot_role() == "host" && is_host(), "J3 boot role host");
    check(fi("alifeoff", -1) == 0 && fi("synctime", -1) == 0 && fi("aiwatch", -1) == 1 && fi("relmir", -1) == 1,
          "J3 host role defaults at boot");
    check(fi("menurole", 0) == 1, "J3 menurole flag row default 1");
    check(!set_session_role("host", "same"), "J3 same role: no switch");
    g_log.clear();
    bool sw = set_session_role("client", "test join");
    check(sw && role() == "client" && is_client() && !is_host() && boot_role() == "host",
          "J3 runtime switch to client");
    check(cbs == 1 && cbTo == "client", "J3 role callback fired once");
    check(has_log("role.switch from=host to=client why=\"test join\" boot=host"), "J3 role switch logged");
    check(fi("alifeoff", -1) == 1 && fi("synctime", -1) == 1 && fi("syncthresh", -1) == 300 && fi("qnode", -1) == 1 &&
              fi("emstart", -1) == 2,
          "J3 client role defaults applied");
    check(fi("aiwatch", -1) == 0 && fi("relmir", -1) == 0 && fi("lockfirst", -1) == 0 && fi("qmrmhost", -1) == 0,
          "J3 host-only defaults back to base");
    flags_poll(41, true);
    check(fi("relfoe", -1) == 1, "J3 flags.txt value wins over the role default");
    check(has_log("flags.role_defaults role=client changed="), "J3 role defaults logged");
    g_log.clear();
    log("x");
    check(!g_log.empty() && g_log.back() == "[NOLA:client] x", "J3 log prefix follows the runtime role");
    fset("emstart", Val::I(5), "test");
    set_session_role("", "test end");
    check(role() == "host" && is_host() && cbs == 2 && cbTo == "host", "J3 back to the boot role");
    check(fi("alifeoff", -1) == 0 && fi("synctime", -1) == 0 && fi("aiwatch", -1) == 1, "J3 host defaults back");
    check(fi("emstart", -1) == 5, "J3 a cfg value is kept across a role switch");
    fset("emstart", Val::I(0), "test");
    write_text(fp, "beacon=1\nnatnpc=1\n", false);
    flags_poll(42, true);
}

// A client editing a host-controlled option (flags.txt, console, or a stale file at join) gets a
// warning; the host and non-host-controlled options stay quiet.
static void t_hc_local(const std::wstring &dir)
{
    std::wstring fp = dir + L"flags.txt";
    check(is_host(), "hc_local test starts as host");
    write_text(fp, "beacon=1\ncjoin=0\n", false);
    g_log.clear();
    flags_poll(70, true);
    check(fi("cjoin", -1) == 0 && !has_log("flags.hc_local"), "hc_local: a host edit of an hc option does not warn");
    fset("cjoin", Val::I(1), "console");
    check(!has_log("flags.hc_local"), "hc_local: a host console set does not warn");
    write_text(fp, "beacon=1\ncjoin=0\n", false);
    flags_poll(71, true);

    g_log.clear();
    check(set_session_role("client", "hc test"), "hc_local: switch to client");
    check(has_log("flags.hc_local key=cjoin ") && has_log("role_client"),
          "hc_local: joining as a client with an edited hc option warns");
    check(!has_log("flags.hc_local key=beacon"), "hc_local: a non-hc option never warns");

    g_log.clear();
    write_text(fp, "beacon=1\ncjoin=1\n", false);
    flags_poll(72, true);
    check(has_log("flags.hc_local key=cjoin ") && has_log("why=file") && has_log("adopted=0"),
          "hc_local: a client flags.txt edit of an hc option warns");
    g_log.clear();
    flags_poll(73, true);
    check(!has_log("flags.hc_local"), "hc_local: an unchanged file does not warn again");

    g_log.clear();
    fset("cjoin", Val::I(0), "console");
    check(has_log("flags.hc_local key=cjoin ") && has_log("why=console"),
          "hc_local: a client console set of an hc option warns");
    g_log.clear();
    fset("cjoin", Val::I(1), "hostcfg");
    fset("beacon", Val::I(0), "console");
    check(!has_log("flags.hc_local"), "hc_local: internal sets and non-hc console sets do not warn");

    set_session_role("", "hc test end");
    fset("beacon", Val::I(1), "test");
    write_text(fp, "beacon=1\nnatnpc=1\n", false);
    flags_poll(74, true);
}

// Removes rows a test registered, so later ticks and rearm_all() cannot revive them.
static void drop_rows_from(size_t base)
{
    auto &S = sched();
    S.rows.erase(S.rows.begin() + static_cast<std::ptrdiff_t>(base), S.rows.end());
    S.run.clear();
}

static void t_sched()
{
    auto &S = sched();
    std::vector<std::string> seq;
    int base = (int)S.rows.size();
    every(Mod::x0, "kitT", Rate::t100, [&] { seq.push_back("kit"); }, ord::t100_kitTick);
    every(Mod::x0, "joinT", Rate::t100, [&] { seq.push_back("join"); }, ord::t100_joinTick);
    every(Mod::x0, "qiT", Rate::t100, [&] { seq.push_back("qi"); }, ord::t100_qiTick);
    every(Mod::x0, "rbT", Rate::t100, [&] { seq.push_back("rb"); }, ord::t100_rbTick);
    every(Mod::x0, "itemsT100", Rate::t100, [&] { seq.push_back("cu"); });
    every(Mod::x0, "saveIn", Rate::t100, [&] { seq.push_back("qin"); });
    int n50 = 0, nio = 0, n100 = 0, n250 = 0, n500 = 0, n1000 = 0, nframe = 0, nthrow = 0;
    every(Mod::x0, "io", Rate::t50, [&] { ++nio; });
    every(Mod::x0, "c50", Rate::t50, [&] { ++n50; });
    every(Mod::x0, "c100", Rate::t100, [&] { ++n100; });
    every(Mod::x0, "c250", Rate::t250, [&] { ++n250; });
    every(Mod::x0, "c500", Rate::t500, [&] { ++n500; });
    every(Mod::x0, "c1000", Rate::t1000, [&] { ++n1000; });
    every(Mod::x0, "cframe", Rate::frame, [&] { ++nframe; });
    every(Mod::x0, "thrower", Rate::frame, [&] {
        ++nthrow;
        throw std::runtime_error("x");
    });
    int gated = 0;
    every(Mod::bodies, "gated", Rate::frame, [&] { ++gated; });
    S.active = [](Mod m) { return m != Mod::bodies; };
    S.last = -1;
    S.aIo = 0;
    S.a50 = 0;
    S.a100 = 0;
    S.a250 = 0;
    S.a500 = 0;
    S.a1000 = 0;
    S.ioUrgent = false;
    S.ioUrgentAt = -1e9;
    S.ioUrgentP0 = false;
    S.ioUrgentP0At = -1e9;
    double t = 100;
    double tc = t;
    S.clock = [&] { return tc; };
    tc = t;
    S.tick(t);
    seq.clear();
    n50 = nio = n100 = n250 = n500 = n1000 = nframe = 0;
    for (int i = 1; i <= 600; ++i)
    {
        tc = t + i / 60.0;
        S.tick(tc);
    }
    check(nframe == 600, "frame rows every tick");
    int want50 = (int)(10 * std::clamp<int64_t>(fi("iohz", 30), 10, 60));
    check(n50 >= want50 - 1 && n50 <= want50 + 1, "t50 cadence " + std::to_string(n50));
    check(nio >= want50 - 1 && nio <= want50 + 1, "io cadence " + std::to_string(nio));
    check(n100 >= 99 && n100 <= 101, "t100 cadence " + std::to_string(n100));
    check(n250 >= 39 && n250 <= 41, "t250 cadence " + std::to_string(n250));
    check(n500 >= 19 && n500 <= 21, "t500 cadence " + std::to_string(n500));
    check(n1000 >= 9 && n1000 <= 10, "t1000 cadence " + std::to_string(n1000));
    int beforeUrg = n50;
    int beforeIo = nio;
    io_urgent("test_kill");
    tc = t + 10.02;
    S.tick(tc);
    check(nio == beforeIo + 1 && n50 == beforeUrg, "io_urgent fires decoupled x0/io without firing t50");
    check(nthrow == 10, "thrower off after x0errmax, re-armed once at +5 s, off again " + std::to_string(nthrow));
    check(gated == 0, "inactive module rows skipped");
    check(
        seq.size() >= 6 && seq[0] == "join" && seq[1] == "rb" && seq[2] == "qin" && seq[3] == "cu" && seq[4] == "kit" &&
            seq[5] == "qi",
        "row order join rb questIn catchupIn kit qi:" + [&] {
            std::string r;
            for (size_t i = 0; i < seq.size() && i < 6; ++i)
                r += " " + seq[i];
            return r;
        }());
    check(order_of("save100") == ord::t100_joinTick && order_of("quest100") == ord::t100_rbTick &&
              order_of("nosuchrow") == ord::none,
          "order_of name table");
    bool posted = false, aft = false;
    post([&] { posted = true; });
    after(Mod::x0, -1, [&] { aft = true; });
    tc = t + 11;
    S.tick(tc);
    check(posted && aft, "post and after run");
    drop_rows_from(base);
    S.active = nullptr;
    S.clock = nullptr;
}

static void t_sched_rearm()
{
    auto &S = sched();
    const size_t base = S.rows.size();
    double tc = 500;
    S.clock = [&] { return tc; };
    S.active = [](Mod m) { return m == Mod::items || m == Mod::quest; };
    S.last = -1;
    bool failI = true, failQ = true;
    int runsI = 0;
    const int idxI = every(Mod::items, "rearmI", Rate::frame, [&] {
        ++runsI;
        if (failI)
            throw std::runtime_error("items");
    });
    const int idxQ = every(Mod::quest, "rearmQ", Rate::frame, [&] {
        if (failQ)
            throw std::runtime_error("quest");
    });
    auto row = [&](int idx) -> in::Row & { return S.rows[static_cast<size_t>(idx)]; };
    auto tick_at = [&](double at) {
        tc = at;
        S.tick(at);
    };
    // Ticks forward from the current time until the row trips off (errmax consecutive throws).
    auto trip = [&](int idx) {
        const double t0 = tc;
        for (int k = 1; k <= 20 && !row(idx).off; ++k)
            tick_at(t0 + k / 60.0);
    };

    trip(idxI);
    trip(idxQ);
    const double tripT = tc;
    check(row(idxI).off && !row(idxI).rs.perm && std::fabs(row(idxI).rs.nextRearmAt - (tripT + 5.0)) < 1e-9,
          "rearm: errmax throws take the row off with a 5 s backoff");
    const int beforeI = runsI;
    tick_at(tripT + 4.9);
    check(runsI == beforeI && row(idxI).off, "rearm: row stays skipped before the backoff expires");
    tick_at(tripT + 5.0);
    check(runsI == beforeI + 1 && row(idxI).rs.rearms == 1 && !row(idxI).off,
          "rearm: row re-arms at +5 s and runs again");

    // Two more backoffs (15 s, then 60 s); the fourth trip is permanent.
    const double waits[] = {15.0, 60.0};
    for (int c = 0; c < 2; ++c)
    {
        trip(idxI);
        const double due = row(idxI).rs.nextRearmAt;
        check(row(idxI).off && !row(idxI).rs.perm && std::fabs(due - (tc + waits[c])) < 1e-9,
              "rearm: later trips back off 15 s, then 60 s");
        const int before = runsI;
        tick_at(due - 0.5);
        check(runsI == before && row(idxI).off, "rearm: row stays skipped until the longer backoff expires");
        tick_at(due);
        check(runsI == before + 1 && row(idxI).rs.rearms == c + 2 && !row(idxI).off,
              "rearm: row re-arms after the longer backoff");
    }
    trip(idxI);
    check(row(idxI).off && row(idxI).rs.perm, "rearm: after three re-arms the next trip is permanent");
    const int beforePerm = runsI;
    tick_at(tc + 1000.0);
    check(runsI == beforePerm && row(idxI).off, "rearm: permanently off row never re-arms on its own");

    // rearm_all() clears only the named module.
    check(row(idxQ).off && row(idxQ).rs.perm, "rearm: quest row is permanently off before rearm_all");
    const int n1 = rearm_all("items");
    check(n1 >= 1 && !row(idxI).off && !row(idxI).rs.perm && row(idxI).rs.rearms == 0,
          "rearm: rearm_all(items) re-arms the items row");
    check(row(idxQ).off && row(idxQ).rs.perm, "rearm: rearm_all(items) leaves the quest row off");
    failI = false;
    check(rearm_all(nullptr) >= 1 && !row(idxQ).off && !row(idxQ).rs.perm,
          "rearm: rearm_all(nullptr) re-arms every module");

    // After a re-arm, 60 s of clean running clears the re-arm count.
    trip(idxQ);
    const double dueQ = row(idxQ).rs.nextRearmAt;
    failQ = false;
    tick_at(dueQ);
    check(row(idxQ).rs.rearms == 1 && !row(idxQ).off, "rearm: quest re-arms at +5 s");
    tick_at(dueQ + 30.0);
    check(row(idxQ).rs.rearms == 1, "rearm: re-arm count holds inside the 60 s clean window");
    tick_at(dueQ + 61.0);
    check(row(idxQ).rs.rearms == 0 && row(idxQ).rs.cleanSince == 0, "rearm: 60 s clean run resets the re-arm count");

    Bridge b;
    b.snapcbs.push_back({Mod::items, [](const Snap &) {}, 5, true});
    check(b.rearm("quest") == 0 && b.snapcbs[0].off, "rearm: Bridge::rearm ignores other modules");
    check(b.rearm("items") == 1 && !b.snapcbs[0].off && b.snapcbs[0].errs == 0,
          "rearm: Bridge::rearm re-arms the matching callback");

    drop_rows_from(base);
    S.clock = nullptr;
    S.active = nullptr;
}

static void t_seh_module_bounds()
{
    nola::seh::init_module_bounds();
    const uint64_t exe = nola::seh::exe_base();
    const uint64_t mod = nola::seh::nola_base();
    check(exe != 0 && mod != 0, "seh: init_module_bounds caches the exe and NOLA module bases from PE headers");
    check(nola::seh::classify(exe) == nola::seh::kExe, "seh: the exe base classifies as exe");
    check(nola::seh::rva_of(exe + 0x1000, nola::seh::kExe) == 0x1000, "seh: rva_of is the offset inside the exe");
    check(nola::seh::rva_of(mod, nola::seh::kNola) == 0, "seh: rva_of of the NOLA module base is zero");
    check(nola::seh::rva_of(exe + 0x1000, nola::seh::kOther) == 0, "seh: rva_of is zero outside the known modules");
    // Exercise distinct exe and NOLA module ranges so kNola classification and rva_of(kNola) are not masked by
    // exe==mod.
    {
        auto &st = nola::seh::detail::ring();
        const uintptr_t fakeExe = 0x140000000ULL;
        const uintptr_t fakeNola = 0x180000000ULL;
        st.exeBase.store(fakeExe, std::memory_order_relaxed);
        st.exeEnd.store(fakeExe + 0x100000ULL, std::memory_order_relaxed);
        st.nolaBase.store(fakeNola, std::memory_order_relaxed);
        st.nolaEnd.store(fakeNola + 0x50000ULL, std::memory_order_relaxed);
        check(nola::seh::classify(fakeExe + 0x1234) == nola::seh::kExe,
              "seh: address inside disjoint exe range classifies as exe");
        check(nola::seh::classify(fakeNola + 0x2345) == nola::seh::kNola,
              "seh: address inside disjoint NOLA range classifies as nola");
        check(nola::seh::classify(fakeNola + 0x60000) == nola::seh::kOther,
              "seh: address outside both disjoint ranges classifies as other");
        check(nola::seh::rva_of(fakeExe + 0x1234, nola::seh::kExe) == 0x1234,
              "seh: rva_of subtracts exe_base on disjoint exe range");
        check(nola::seh::rva_of(fakeNola + 0x2345, nola::seh::kNola) == 0x2345,
              "seh: rva_of subtracts nola_base on disjoint NOLA range");
        check(nola::seh::rva_of(fakeNola + 0x2345, nola::seh::kOther) == 0,
              "seh: rva_of is zero for kOther on disjoint ranges");
        nola::seh::init_module_bounds();
    }
    // PE guard: a well-formed header block yields its SizeOfImage; a bad MZ or PE signature, or a null base, is
    // rejected.
    struct FakePe
    {
        IMAGE_DOS_HEADER dos;
        uint8_t gap[0x80 - sizeof(IMAGE_DOS_HEADER)];
        IMAGE_NT_HEADERS nt;
    };
    FakePe pe{};
    pe.dos.e_magic = IMAGE_DOS_SIGNATURE;
    pe.dos.e_lfanew = 0x80;
    pe.nt.Signature = IMAGE_NT_SIGNATURE;
    pe.nt.OptionalHeader.SizeOfImage = 0x2000;
    uintptr_t peEnd = 0;
    const auto peBase = reinterpret_cast<uintptr_t>(&pe);
    check(nola::seh::pe_image_end(peBase, peEnd) && peEnd == peBase + 0x2000,
          "seh: a PE header block yields its SizeOfImage end");
    FakePe badMz = pe;
    badMz.dos.e_magic = 0;
    check(!nola::seh::pe_image_end(reinterpret_cast<uintptr_t>(&badMz), peEnd),
          "seh: a block without the MZ signature is rejected");
    FakePe badPe = pe;
    badPe.nt.Signature = 0;
    check(!nola::seh::pe_image_end(reinterpret_cast<uintptr_t>(&badPe), peEnd),
          "seh: a block without the PE signature is rejected");
    check(!nola::seh::pe_image_end(0, peEnd), "seh: a null module base is rejected");
}

static void t_seh_fault_ring()
{
    nola::seh::reset_for_test();
    nola::seh::init_module_bounds();
    int tmp = 0;
    check(!nola::seh::rd_val(static_cast<const int *>(nullptr), tmp), "seh: null read is caught and returns false");
    check(nola::seh::total_faults() == 1, "seh: null read recorded once");
    nola::seh::FaultRec recs[4];
    const size_t n = nola::seh::drain(recs, 4);
    check(n == 1 && recs[0].code == EXCEPTION_ACCESS_VIOLATION && std::string(recs[0].site) == "rd_val" &&
              recs[0].rip != 0 && recs[0].caller != 0,
          "seh: drain yields the access violation with site rd_val, rip and caller");
    EXCEPTION_RECORD er{};
    er.ExceptionCode = STATUS_STACK_OVERFLOW;
    EXCEPTION_POINTERS ep{&er, nullptr};
    check(nola::seh::filter(&ep, "test", nullptr) == EXCEPTION_CONTINUE_SEARCH,
          "seh: stack overflow continues the search");
    check(nola::seh::total_faults() == 1, "seh: stack overflow is not recorded");
    nola::seh::reset_for_test();
}

static void t_seh_ring_seq()
{
    nola::seh::reset_for_test();
    nola::seh::detail::RingState &st = nola::seh::detail::ring();
    // A writer 64 faults behind finds the slot already published by a newer record and must leave it untouched.
    nola::seh::FaultRec newer{};
    newer.seq = 65;
    newer.code = 1;
    newer.site = "new";
    nola::seh::FaultRec stale{};
    stale.seq = 1;
    stale.code = 2;
    stale.site = "stale";
    check(nola::seh::detail::publish(st, 65, newer), "seh ring: newer record publishes into its slot");
    check(!nola::seh::detail::publish(st, 1, stale) && st.slots[1].seq.load() == (65ULL << 1) &&
              st.slots[1].rec.seq == 65 && nola::seh::dropped_total() == 1,
          "seh ring: stale writer 64 faults behind cannot regress the slot");
    nola::seh::reset_for_test();

    // A claimed sequence that never publishes must not wedge drain(): the gap is held for one tick, then skipped.
    EXCEPTION_RECORD er{};
    er.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    EXCEPTION_POINTERS ep{&er, nullptr};
    nola::seh::filter(&ep, "gap_a", nullptr);
    st.writeSeq.fetch_add(1);
    nola::seh::filter(&ep, "gap_b", nullptr);
    nola::seh::FaultRec recs[4];
    check(nola::seh::drain(recs, 4) == 1 && recs[0].seq == 1,
          "seh ring: drain yields seq 1 and holds on the unpublished gap for one tick");
    check(nola::seh::drain(recs, 4) == 1 && recs[0].seq == 3 && nola::seh::skipped_total() == 1,
          "seh ring: unpublished gap is skipped on the next tick and seq 3 still drains");
    nola::seh::reset_for_test();
}

static void t_ref()
{
    int a = 0;
    Ref r;
    r.idx = 5;
    r.serial = 7;
    r.raw = &a;
    r.name = 42;
    SlotView s{true, &a, 7, false, &a, 42};
    check(ref_check(r, s), "ref ok");
    SlotView s2 = s;
    s2.serial = 8;
    check(!ref_check(r, s2), "ref serial change");
    SlotView s3 = s;
    s3.obj = nullptr;
    check(!ref_check(r, s3), "ref slot reused");
    SlotView s4 = s;
    s4.dead = true;
    check(!ref_check(r, s4), "ref dead");
    SlotView s5 = s;
    s5.name = 43;
    check(!ref_check(r, s5), "ref renamed");
    SlotView s6 = s;
    s6.cls = nullptr;
    check(!ref_check(r, s6), "ref no class");
    SlotView s7 = s;
    s7.ok = false;
    check(!ref_check(r, s7), "ref slot gone");
    Ref r0 = r;
    r0.serial = 0;
    SlotView s8 = s;
    s8.serial = 99;
    check(ref_check(r0, s8), "ref serial 0 not compared");
    Ref rn;
    check(!ref_check(rn, s), "ref empty");
}

static void t_data()
{
    auto names = data_res_names();
    check(names.size() >= 19, "embedded resources " + std::to_string(names.size()));
    int d1Count = 0;
    for (auto &n : names)
    {
        std::string t;
        check(data(n, t) && !t.empty(), "data " + n);
        size_t nl = t.find('\n');
        std::string_view hdr(t.data(), nl == std::string::npos ? t.size() : nl);
        if (!hdr.empty() && hdr.back() == '\r')
            hdr.remove_suffix(1);
        if (n.size() > 4 && n.substr(n.size() - 4) == "_TSV" && hdr.size() >= 4 &&
            hdr.substr(hdr.size() - 4) == "\tt\tv")
        {
            std::vector<TsvRow> rows;
            std::string err;
            bool ok = tsv_d1_text(t, rows, &err);
            check(ok && !rows.empty(), "tsv " + n + " " + err);
            ++d1Count;
        }
    }
    check(d1Count >= 10, "d1 tsv count " + std::to_string(d1Count));
    std::vector<TsvRow> rows;
    std::string err;
    check(tsv_d1_text("k1\tt\tv\nskey\ti\t5\n", rows, &err) && rows.size() == 1 && rows[0].v == "5", "tsv mini valid");
    check(!tsv_d1_text("#D1\tk\ts\nkey\ti\t5\n", rows, &err), "tsv mini rejects bad header");
}

static void t_bridge(const std::wstring &dir)
{
    Bridge H, C;
    H.sid = "1700000000-42";
    C.sid = "1700000000-43";
    H.own.push_back({Mod::x0, "H", nullptr, "#H:host,v37,c1,Medium,a1b2c3", true});
    H.own.push_back({Mod::x0, "J", nullptr, "#J:e1|e2", true});
    H.own.push_back({Mod::x0, "@W", nullptr, "W1~rifle", true});
    Bridge::LocalIn L;
    L.ok = true;
    L.x = 100.04;
    L.y = -20.06;
    L.z = 3;
    L.vx = 1.25;
    L.vy = -0.05;
    L.yaw = 90.44;
    L.pt = -12.34;
    fset("netrel", Val::I(0), "test");
    std::string body = H.make_body(L, 1.5);
    std::string want =
        "{\"v\":2,\"sid\":\"1700000000-42\",\"f\":1,\"t\":1.500,\"x\":100.0,\"y\":-20.1,\"z\":3.0,\"vx\":1.2,\"vy\":-0."
        "1,\"yaw\":90.4,\"pt\":-12.3,\"gt\":-1.0,\"wt\":-1.0,\"wx\":-1,\"avmesh\":\"\",\"avparts\":\"\",\"x1\":\"W1~"
        "rifle#H:host,v37,c1,Medium,a1b2c3#J:e1|e2\",\"shots\":\"\",\"need\":\"\",\"apps\":[],\"npcs\":[]}";
    check(body == want, "make_body format\n got  " + body + "\n want " + want);
    char lua[512];
    std::snprintf(lua, sizeof lua, "%.1f %.1f %.1f %.1f", 100.04, -20.06, 1.25, -0.05);
    check(std::string(lua) == "100.0 -20.1 1.2 -0.1", "printf rounding as Lua string.format");
    bool ch = false;
    C.take_in(body, 1.6, ch);
    check(ch && C.snap.ok && C.snap.has_pos, "take_in new snapshot");
    check(C.snap.x == 100.0 && C.snap.y == -20.1 && C.snap.yaw == 90.4 && C.snap.t == 1.5, "take_in numbers");
    check(C.snap.x1raw == "W1~rifle#H:host,v37,c1,Medium,a1b2c3#J:e1|e2", "take_in x1");
    check(C.snap.sid == "1700000000-42", "take_in sid");
    check(C.peer.p.state == Peer::up && C.peer.p.role == "host" && C.peer.p.nonce == "a1b2c3" && !C.peer.p.live,
          "peer up, not live yet");
    std::string b2 = H.make_body(L, 1.6);
    C.take_in(b2, 1.7, ch);
    check(ch && C.peer.p.live && C.snap.seq == 2, "peer live after second t");
    C.take_in(b2, 1.8, ch);
    check(!ch && C.snap.seq == 2, "same t not new");
    C.take_in("{\"v\":1,\"t\":1}", 1.9, ch);
    check(!ch && C.proto_err == "remote_v=1 local_v=2", "proto error text");
    check(!C.logs.empty() && C.logs.back().rfind("net.proto_err view=0 remote_v=1 local_v=2 act=ignore", 0) == 0,
          "proto error log");
    std::string q;
    bool qhas = false;
    H.mbox.on = [] { return true; };
    H.mbox.put = [&](std::string s) {
        q = std::move(s);
        qhas = true;
    };
    H.mbox.get = [&](std::string &s) {
        s = std::string("{\"v\":2,\"sid\":\"z\",\"f\":1,\"t\":3.000,\"x\":1.0,\"y\":2.0,\"z\":3.0,\"vx\":0.0,\"vy\":0."
                        "0,\"yaw\":0.0,\"x1\":\"#K:a\"}") +
            '\x1a' + "junk";
        return true;
    };
    int64_t outs = H.outs;
    bool c2 = H.io_step(L, 3.1);
    check(qhas && H.outs == outs + 1 && c2 && H.snap.x1raw == "#K:a" && H.reads == 1, "mailbox io_step + 0x1A cut");
    Bridge F;
    F.sid = "s";
    write_text(bridge_file(L"in.json"),
               "{\"v\":2,\"sid\":\"q\",\"f\":1,\"t\":4.000,\"x\":5.0,\"y\":6.0,\"z\":7.0,\"vx\":0.0,\"vy\":0.0,\"yaw\":"
               "0.0,\"x1\":\"\"}",
               false);
    bool c3 = F.io_step(L, 4.0);
    std::string outj;
    check(c3 && F.snap.z == 7.0 && read_text(bridge_file(L"out.json"), outj) &&
              outj.rfind("{\"v\":2,\"sid\":\"s\"", 0) == 0,
          "file io_step");
    Bridge::LocalIn none;
    int64_t np = F.nopawn;
    check(!F.io_step(none, 4.1) && F.nopawn == np + 1, "no pawn: no write");
    remove_file(bridge_file(L"in.json"));
    remove_file(bridge_file(L"out.json"));
    check(x1_strip("W1~x#A:1#B:2#C:3", {"B"}, true) == "#A:1#C:3", "x1_strip");
    std::string o;
    check(x1_first("#AB:1#A:2", "A", o) && o == "2", "x1_first exact tag");
    fset("netrel", Val::I(1), "test");
}

static void t_wire_bytes()
{
    fset("netrel", Val::I(0), "test");
    Bridge H;
    H.sid = "1700000000-45";
    H.own.push_back({Mod::x0, "H", nullptr, "#H:host,v37", true});
    H.own.push_back({Mod::x0, "J", nullptr, "#J:e1|e2", true});
    Bridge::LocalIn L;
    L.ok = true;
    const uint64_t hLen = std::string("#H:host,v37").size();
    const uint64_t jLen = std::string("#J:e1|e2").size();
    H.make_body(L, 1.5);
    check(H.own[0].wireBytes == hLen && H.own[1].wireBytes == jLen, "wire bytes per tag after one body");
    H.make_body(L, 1.6);
    check(H.own[0].wireBytes == 2 * hLen && H.own[1].wireBytes == 2 * jLen, "wire bytes accumulate per tag");
    H.wire_window_rotate(10.0);
    check(H.wire_top_tags(11.0, 5).empty(), "wire window rotation clears rates");
    H.make_body(L, 11.5);
    const std::string top = H.wire_top_tags(12.0, 5);
    check(top.rfind("H:", 0) == 0 && top.find("J:") != std::string::npos, "wire top tags ranked by rate: " + top);
    check(H.wire_top_tags(12.0, 1).find(',') == std::string::npos, "wire top tags honor top_n");
    fset("netrel", Val::I(1), "test");
}

static void t_fake_pair()
{
    fset("netrel", Val::I(1), "test");
    Bridge H, C;
    H.sid = "100-1";
    C.sid = "100-2";
    std::string hj;
    H.own.push_back({Mod::x0, "H", nullptr, "#H:host,v37,c1,Medium,aaaa01", true});
    H.own.push_back({Mod::x0, "J", nullptr, "", true});
    C.own.push_back({Mod::x0, "H", nullptr, "#H:client,v37,c1,Medium,bbbb02", true});
    std::string h2c, c2h;
    bool h2cNew = false, c2hNew = false;
    H.mbox.on = C.mbox.on = [] { return true; };
    H.mbox.put = [&](std::string s) {
        h2c = std::move(s);
        h2cNew = true;
    };
    C.mbox.put = [&](std::string s) {
        c2h = std::move(s);
        c2hNew = true;
    };
    bool link = true;
    H.mbox.get = [&](std::string &s) {
        if (!c2hNew || !link)
            return false;
        s = c2h;
        c2hNew = false;
        return true;
    };
    C.mbox.get = [&](std::string &s) {
        if (!h2cNew || !link)
            return false;
        s = h2c;
        h2cNew = false;
        return true;
    };
    Bridge::LocalIn L;
    L.ok = true;
    std::map<std::string, int> seenJ;
    std::string lastJ;
    for (int i = 0; i < 400; ++i)
    {
        double t = 10 + i * 0.1;
        link = !(t >= 20 && t < 23);
        if (i == 50)
            H.own[1].cache = "#J:ev1";
        if (i == 52)
            H.own[1].cache = "";
        if (i == 105)
            H.own[1].cache = "#J:ev2";
        if (i == 106)
            H.own[1].cache = "";
        L.x = i;
        H.io_step(L, t);
        C.io_step(L, t + 0.01);
        std::string cur = C.has_merged ? std::string() : C.snap.x1;
        std::string j;
        if (x1_first(C.snap.x1, "J", j) && j != lastJ)
            for (auto e : split_nonempty(j, '|'))
                seenJ[std::string(e)]++;
        lastJ = j;
    }
    check(seenJ.count("ev1") == 1, "fake pair: ev1 delivered");
    check(seenJ.count("ev2") == 1, "fake pair: ev2 (sent inside the 3 s gap) delivered by netrel resend");
    check(H.nr.acked && C.nr.acked, "fake pair: both sides acked");
    check(C.peer.p.role == "host" && H.peer.p.role == "client" && C.peer.p.live && H.peer.p.live,
          "fake pair: peers up and live");
    std::string hs = H.nr.ack_out;
    check(!hs.empty() && hs.rfind("#AK:bbbb02.", 0) == 0, "fake pair: host acks the client nonce");
    bool resent = false, rel10 = false;
    for (auto &l : H.logs)
    {
        if (l.find("net.rel_resend item=\"J=ev2\"") != std::string::npos)
            resent = true;
        if (l.find("net.rel10 pend=") != std::string::npos && l.find(" resend=") != std::string::npos &&
            l.find(" ack_rx=") != std::string::npos && l.find(" ack_tx=") != std::string::npos)
            rel10 = true;
    }
    check(resent, "fake pair: resend logged");
    check(rel10, "fake pair: net.rel10 telemetry logged");
    double recv0 = C.snap.recv;
    for (int i = 0; i < 150; ++i)
    {
        link = false;
        C.io_step(L, 50 + i * 0.1);
    }
    check(C.snap.recv == recv0, "fake pair: unchanged snapshots keep recv");
    check(C.peer.p.state == Peer::silent, "fake pair: unchanged snapshots still age the peer");
}

static std::string hub_split(const std::string &body, int v)
{
    size_t vb = body.find(",\"vx1\":[");
    std::string base = vb == std::string::npos ? body : body.substr(0, vb) + "}";
    if (v == 0 || vb == std::string::npos)
        return base;
    std::vector<std::string> xs;
    size_t i = vb + 8;
    while (i < body.size() && body[i] == '"')
    {
        size_t e = body.find('"', i + 1);
        xs.push_back(body.substr(i + 1, e - i - 1));
        i = e + 1;
        if (i < body.size() && body[i] == ',')
            ++i;
    }
    if ((size_t)v > xs.size())
        return base;
    size_t xb = base.find("\"x1\":\"") + 6;
    size_t xe = base.find('"', xb);
    return base.substr(0, xb) + xs[(size_t)v - 1] + base.substr(xe);
}

static void t_views()
{
    fset("netrel", Val::I(1), "test");
    Bridge H, F;
    Bridge C[4];
    H.sid = F.sid = "200-1";
    H.nonce = F.nonce = "ab0001";
    std::string jv;
    H.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,ab0001"); }, "", false});
    H.own.push_back({Mod::x0, "J", [&] { return jv; }, "", false});
    F.own.push_back({Mod::x0, "H", nullptr, "#H:host,v37,c1,Medium,ab0001", true});
    F.own.push_back({Mod::x0, "J", nullptr, "", true});
    H.ownv.push_back({Mod::x0, "D", [](int v) { return "d" + std::to_string(v); }});
    std::string nonces[4] = {"cc0001", "cc0002", "cc0003", "cc0004"};
    for (int k = 0; k < 4; ++k)
    {
        C[k].sid = "300-" + std::to_string(k + 1);
        C[k].own.push_back({Mod::x0, "H", nullptr, "#H:client,v37,c1,Medium," + nonces[k], true});
        C[k].own.push_back({Mod::x0, "U", nullptr, "", true});
    }
    Roster ro;
    ro.on = true;
    ro.max = 4;
    ro.seq = 1;
    bool ros_on = true;
    H.mbox.roster = [&](Roster &r) {
        if (!ros_on)
            return false;
        r = ro;
        return true;
    };
    std::string h_out, c_out[4];
    bool c_new[4] = {false, false, false, false};
    H.mbox.on = [] { return true; };
    H.mbox.put = [&](std::string s) { h_out = std::move(s); };
    auto with_pid = [](const std::string &s, int pid) {
        return "{\"v\":2,\"pid\":" + std::to_string(pid) + "," + s.substr(7);
    };
    H.mbox.get = [&](std::string &s) {
        if (!c_new[0])
            return false;
        s = with_pid(c_out[0], 1);
        c_new[0] = false;
        return true;
    };
    H.mbox.vget = [&](int v, std::string &s) {
        if (v < 1 || v > 3 || !c_new[v])
            return false;
        s = with_pid(c_out[v], v + 1);
        c_new[v] = false;
        return true;
    };
    for (int k = 0; k < 4; ++k)
    {
        C[k].mbox.on = [] { return true; };
        C[k].mbox.put = [&, k](std::string s) {
            c_out[k] = std::move(s);
            c_new[k] = true;
        };
        C[k].mbox.get = [&, k](std::string &s) {
            if (h_out.empty())
                return false;
            s = hub_split(h_out, k);
            return true;
        };
    }
    int con0 = 0, conv[4] = {0, 0, 0, 0}, sess[4] = {0, 0, 0, 0};
    H.cons.push_back({Mod::x0, "U", [&](std::string_view, const Snap &) { ++con0; }});
    H.consv.push_back({Mod::x0, "U", [&](std::string_view, const Snap &, int v) { ++conv[v]; }});
    H.sesscbs.push_back({Mod::x0, [&](int v, const Peer &) { ++sess[v]; }});
    std::map<int, std::set<std::string>> seenJ;
    std::string dlast[4];
    Bridge::LocalIn L;
    L.ok = true;
    for (int i = 0; i < 200; ++i)
    {
        double t = 50 + i * 0.1;
        L.x = i;
        if (i == 40)
            jv = "#J:ev1";
        if (i == 42)
            jv.clear();
        if (i == 60)
            C[2].own[1].cache = "#U:u2";
        if (i == 62)
            C[2].own[1].cache = "";
        H.run_producers();
        H.io_step(L, t);
        H.dispatch();
        for (int k = 0; k < 4; ++k)
        {
            C[k].io_step(L, t + 0.01 * (k + 1));
            std::string j;
            if (x1_first(C[k].snap.x1, "J", j))
                for (auto e : split_nonempty(j, '|'))
                    seenJ[k].insert(std::string(e));
            x1_first(C[k].snap.x1, "D", dlast[k]);
        }
    }
    check(H.views_n() == 4 && H.hub_host(), "views: hub host has 4 views");
    bool up = true, acked = true, pids = true;
    std::set<std::string> sids;
    for (int v = 0; v < 4; ++v)
    {
        up = up && H.vw[(size_t)v].peer.p.state == Peer::up && H.vw[(size_t)v].peer.p.live &&
             H.vw[(size_t)v].peer.p.sessions == 1;
        acked = acked && H.vw[(size_t)v].nr.acked && C[v].nr.acked &&
                H.vw[(size_t)v].nr.ack_out.rfind("#AK:" + nonces[v] + ".", 0) == 0;
        pids = pids && H.vw[(size_t)v].snap.pid == v + 1 && H.vw[(size_t)v].peer.p.pid == v + 1;
        sids.insert(H.vw[(size_t)v].snap.sid);
    }
    check(up && sids.size() == 4, "views: 4 peers up, live, one session each, 4 distinct sids");
    check(pids, "views: pid from the relay text = view + 1");
    check(acked, "views: one NetRel per view, every client acked by its own #AK");
    bool allJ = true;
    for (int k = 0; k < 4; ++k)
        allJ = allJ && seenJ[k].count("ev1") == 1;
    check(allJ, "views: a common reliable tag reaches all 4 clients");
    check(dlast[0] == "d0" && dlast[1] == "d1" && dlast[2] == "d2" && dlast[3] == "d3",
          "views: personal producer, each client gets its own part (" + dlast[0] + " " + dlast[1] + " " + dlast[2] +
              " " + dlast[3] + ")");
    check(con0 == 0 && conv[2] >= 1 && conv[0] == 0 && conv[1] == 0 && conv[3] == 0,
          "views: #U of view 2 goes to on_tag_view(view 2) only, not to the view-0 on_tag");
    check(sess[0] == 1 && sess[1] == 1 && sess[2] == 1 && sess[3] == 1, "views: on_view_session once per view");
    check(H.rneed.empty() && H.vx1.size() == 3, "views: vx1 carries views 1-3");
    ros_on = false;
    H.io_step(L, 80);
    check(H.views_n() == 1 && !H.vw[1].snap.ok && !H.vw[3].snap.ok && H.vw[0].snap.ok,
          "views: roster off closes views 1-3, view 0 kept");
    Bridge G;
    G.sid = "200-1";
    G.nonce = "ab0001";
    G.own.push_back({Mod::x0, "H", nullptr, "#H:host,v37,c1,Medium,ab0001", true});
    G.own.push_back({Mod::x0, "J", nullptr, "", true});
    G.mbox.roster = [](Roster &) { return false; };
    fset("netrel", Val::I(0), "test");
    std::string fb = F.make_body(L, 90), gb = G.make_body(L, 90);
    check(fb == gb && fb.find("vx1") == std::string::npos,
          "views: roster off, body byte-equal to a bridge without views");
    fset("netrel", Val::I(1), "test");
}

static void t_hub_tag()
{
    fset("netrel", Val::I(0), "test");
    auto mk = [](Bridge &B, bool hubp) {
        B.sid = "200-1";
        B.nonce = "ab0001";
        B.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,ab0001"); }, "", false});
        B.own.push_back({Mod::x0, "QD", [] { return std::string("#QD:h,common"); }, "", false});
        B.own.push_back({Mod::x0, "J", [] { return std::string("#J:ev1"); }, "", false});
        if (hubp)
            B.own[1].pv = [](int v) { return v == 0 ? std::string("#QD:h,common") : "#QD:h,v" + std::to_string(v); };
    };
    Bridge P, Q;
    mk(P, true);
    mk(Q, false);
    P.run_producers();
    Q.run_producers();
    std::string px = P.make_x1(10), qx = Q.make_x1(10);
    check(px == qx && P.vx1.empty(), "hub tag: no roster, x1 byte-equal to a bridge without the hub producer");
    Roster ro;
    ro.on = true;
    ro.max = 3;
    ro.seq = 1;
    P.mbox.roster = [&](Roster &r) {
        r = ro;
        return true;
    };
    Q.mbox.roster = [&](Roster &r) {
        r = ro;
        return true;
    };
    P.ros = ro;
    Q.ros = ro;
    P.run_producers();
    Q.run_producers();
    px = P.make_x1(11);
    qx = Q.make_x1(11);
    check(px == qx, "hub tag: view 0 equal to the common value");
    check(P.vx1.size() == 2 && P.vx1[0] == "#H:host,v37,c1,Medium,ab0001#QD:h,v1#J:ev1" &&
              P.vx1[1] == "#H:host,v37,c1,Medium,ab0001#QD:h,v2#J:ev1",
          "hub tag: each view gets its own value in the tag's own slot (" + (P.vx1.empty() ? std::string() : P.vx1[0]) +
              ")");
    check(Q.vx1.size() == 2 && Q.vx1[0] == qx, "hub tag: without a hub producer every view gets the common value");
    bool refused = !own_tag_hub(Mod::x0, "NOPE_TAG", [](int) { return std::string(); });
    check(refused, "hub tag: refused for a tag that has no own_tag");
    fset("netrel", Val::I(1), "test");
}

static void t_views_ur()
{
    fset("netrel", Val::I(1), "test");
    Bridge H;
    Bridge C[3];
    H.sid = "210-1";
    H.nonce = "ad0001";
    std::string ur;
    H.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,ad0001"); }, "", false});
    H.own.push_back({Mod::x0, "UR", [&] { return ur; }, "", false});
    std::string nonces[3] = {"ce0001", "ce0002", "ce0003"};
    for (int k = 0; k < 3; ++k)
    {
        C[k].sid = "310-" + std::to_string(k + 1);
        C[k].own.push_back({Mod::x0, "H", nullptr, "#H:client,v37,c1,Medium," + nonces[k], true});
    }
    Roster ro;
    ro.on = true;
    ro.max = 3;
    ro.seq = 1;
    H.mbox.roster = [&](Roster &r) {
        r = ro;
        return true;
    };
    std::string h_out, c_out[3];
    bool c_new[3] = {false, false, false};
    bool link[3] = {true, true, true};
    H.mbox.on = [] { return true; };
    H.mbox.put = [&](std::string s) { h_out = std::move(s); };
    auto with_pid = [](const std::string &s, int pid) {
        return "{\"v\":2,\"pid\":" + std::to_string(pid) + "," + s.substr(7);
    };
    H.mbox.get = [&](std::string &s) {
        if (!c_new[0] || !link[0])
            return false;
        s = with_pid(c_out[0], 1);
        c_new[0] = false;
        return true;
    };
    H.mbox.vget = [&](int v, std::string &s) {
        if (v < 1 || v > 2 || !c_new[v] || !link[v])
            return false;
        s = with_pid(c_out[v], v + 1);
        c_new[v] = false;
        return true;
    };
    for (int k = 0; k < 3; ++k)
    {
        C[k].mbox.on = [] { return true; };
        C[k].mbox.put = [&, k](std::string s) {
            c_out[k] = std::move(s);
            c_new[k] = true;
        };
        C[k].mbox.get = [&, k](std::string &s) {
            if (h_out.empty() || !link[k])
                return false;
            s = hub_split(h_out, k);
            return true;
        };
    }
    std::map<int, std::set<std::string>> seen;
    Bridge::LocalIn L;
    L.ok = true;
    for (int i = 0; i < 200; ++i)
    {
        double t = 50 + i * 0.1;
        L.x = i;
        link[1] = !(t >= 55 && t < 58);
        if (i == 60)
            ur = "#UR:2.0,1,P,A012A,2";
        if (i == 62)
            ur.clear();
        H.run_producers();
        H.io_step(L, t);
        H.dispatch();
        for (int k = 0; k < 3; ++k)
        {
            C[k].io_step(L, t + 0.01 * (k + 1));
            std::string u;
            if (x1_first(C[k].snap.x1, "UR", u))
                for (auto e : split_nonempty(u, '|'))
                    seen[k].insert(std::string(e));
        }
    }
    bool all = true;
    for (int k = 0; k < 3; ++k)
        all = all && seen[k].count("2.0,1,P,A012A,2") == 1;
    check(
        all,
        "views: #UR relayed by the host reaches all 3 clients, client 2 through its own NetRel resend after a 3 s gap");
    check(seen[1].size() == 1, "views: #UR delivered once to the client behind the gap");
    bool resent = false;
    for (auto &l : H.logs)
        if (l.find("net.rel_resend item=\"UR=2.0,1,P,A012A,2\"") != std::string::npos)
            resent = true;
    check(resent, "views: host resend of #UR to the client behind the gap logged");
}

static void t_state(const std::wstring &dir)
{
    double hp = 87.25, mx = 100;
    bool alive = true, paused = false;
    std::string lvl = "Zone\"1";
    std::string j = state_json(true, &hp, &mx, &alive, &lvl, &paused);
    size_t c = j.find(',');
    std::string rest = j.substr(c);
    std::string want =
        ",\"role\":\"host\",\"in_world\":true,\"dead\":false,\"health\":87.2,\"max_health\":100.0,\"level\":"
        "\"Zone\\\"1\",\"paused\":false,\"mod_ver\":\"v37-b53-cpp\",\"autowalk\":0,\"god\":0,\"god_methods\":\"-\","
        "\"god_layers\":\"none\",\"pawns\":null,\"npcs_scan\":null,\"mirrors\":null,\"mirror_errs\":null,\"game_tod\":"
        "null,\"weather_tod\":null,\"weather\":null,\"godtest\":null,\"proto_err\":null}";
    check(j.rfind("{\"t\":", 0) == 0 && rest == want, "state_json\n got  " + rest + "\n want " + want);
    check(Flag{"rotate"}.i() == 1 && Flag{"avatarmode"}.s() == "npcpuppet" && Flag{"dobjsec"}.d() == 1.0 &&
              Flag{"aimask"}.i() == 203647,
          "host role defaults from flags_role_host.tsv");
    std::string j2 = state_json(false, nullptr, nullptr, nullptr, nullptr, nullptr);
    check(j2.find(
              "\"in_world\":false,\"dead\":null,\"health\":null,\"max_health\":null,\"level\":null,\"paused\":null") !=
              std::string::npos,
          "state_json out of world");
}

static void t_log()
{
    g_log.clear();
    set_log_level(LogLevel::Info);
    check(log_level() == LogLevel::Info && !log_enabled(LogLevel::Debug) && log_enabled(LogLevel::Info) &&
              log_enabled(LogLevel::Warn),
          "log_level default info");
    log("hello");
    check(!g_log.empty() && g_log.back() == "[NOLA:host] hello", "log line format");
    log(LogLevel::Debug, "suppressed_dbg");
    check(g_log.size() == 1, "debug suppressed at info");
    log(LogLevel::Warn, "warn_msg");
    check(g_log.back() == "[NOLA:host] [WARN] warn_msg", "warn tag format");
    log(LogLevel::Error, "err_msg");
    check(g_log.back() == "[NOLA:host] [ERR] err_msg", "err tag format");
    int dbgCnt = 0;
    check(!log_n(LogLevel::Debug, dbgCnt, 1, "not_counted") && dbgCnt == 0,
          "log_n does not burn counter when level disabled");
    set_log_level(LogLevel::Debug);
    check(log_n(LogLevel::Debug, dbgCnt, 1, "now_counted") && dbgCnt == 1 &&
              g_log.back() == "[NOLA:host] [DBG] now_counted",
          "debug tag format & counter");
    std::string big(2600, 'x');
    logf(LogLevel::Info, "BIG:%s:END", big.c_str());
    check(g_log.back().size() > 2600 && g_log.back().find(":END") != std::string::npos, "logf >2048 B dynamic buffer");
    std::vector<std::pair<LogLevel, std::string>> lvlGot;
    in::log_sink().out_lvl = [&](LogLevel lv, const std::string &ln) { lvlGot.push_back({lv, ln}); };
    log(LogLevel::Warn, "via_out_lvl");
    in::log_sink().out_lvl = nullptr;
    check(lvlGot.size() == 1 && lvlGot[0].first == LogLevel::Warn &&
              lvlGot[0].second == "[NOLA:host] [WARN] via_out_lvl",
          "out_lvl dispatch");
    set_log_level(LogLevel::Info);
    int n = 0;
    log_n(n, 2, "a");
    log_n(n, 2, "a");
    log_n(n, 2, "a");
    int cnt = 0;
    for (auto &l : g_log)
        if (l == "[NOLA:host] a")
            ++cnt;
    check(cnt == 2, "log_n cap");
    g_log.clear();
    log_every("test_sup_key", 0.02, "io.ping v=1");
    log_every("test_sup_key", 0.02, "io.ping v=2");
    log_every("test_sup_key", 0.02, "io.ping v=3");
    Sleep(35);
    log_every("test_sup_key", 0.02, "io.ping v=4");
    check(g_log.size() == 2 && g_log[0] == "[NOLA:host] io.ping v=1" &&
              g_log[1] == "[NOLA:host] io.ping v=4 suppressed=2",
          "log_every appends suppressed=N in logfmt");
    std::string sl = sys_line();
    check(sl.rfind("sys.stat60 ws_mb=", 0) == 0 && sl.find(" peak_mb=") != std::string::npos &&
              sl.find(" priv_mb=") != std::string::npos && sl.find(" hnd=") != std::string::npos &&
              sl.find(" uobj=") != std::string::npos && sl.find(" epoch=") != std::string::npos &&
              sl.find(" hangs=") != std::string::npos,
          "sys_line emits locked sys.stat60 logfmt");
    std::string pl = perf_window_line(false);
    check(pl.rfind("perf.stat60 top=\"", 0) == 0 && pl.find("\" nat=\"") != std::string::npos &&
              pl.find(" tcb_exc=") != std::string::npos && pl.find(" post_drop=") != std::string::npos &&
              pl.find(" findall_top=") != std::string::npos,
          "perf_window_line emits locked perf.stat60 logfmt");
}

static void t_diag()
{
    check(!nola::diag::enabled(), "diag is disabled until the console command enables it");
    g_log.clear();
    nola::diag::set_enabled(false);
    nola::diag::note("test|off", "off", 0, [] { return std::string("NOLA diag must stay off"); });
    check(g_log.empty(), "diag disabled emits nothing");
    nola::diag::set_enabled(true);
    nola::diag::note("test|on", "on", 0, [] { return std::string("NOLA diag first line"); });
    nola::diag::note("test|on", "on", 1, [] { return std::string("NOLA diag suppressed line"); });
    check(g_log.size() == 1 && g_log[0].find("NOLA diag first line") != std::string::npos,
          "diag enabled logs the first key");
    // Heartbeat span after >=60s uses now - e.last (not 0.0s).
    nola::diag::note("test|on", "on", 65.0, [] { return std::string("diag.test step=hb"); });
    check(g_log.size() == 2 && g_log[1].find("hb_suppressed=1 hb_span_s=65.0") != std::string::npos,
          "diag heartbeat reports real span in logfmt");
    // Re-entrant note() inside msg() must not deadlock.
    nola::diag::note("test|reent", "a", 70.0, [] {
        nola::diag::note("test|reent2", "b", 70.0, [] { return std::string("diag.test step=nested"); });
        return std::string("diag.test step=outer");
    });
    check(has_log("diag.test step=nested") && has_log("diag.test step=outer"),
          "diag re-entrant note inside msg does not deadlock");
    // Overflow cap keeps table bounded and normalizes cause to overflow.
    for (int i = 0; i < 4200; ++i)
        nola::diag::note("ovf|" + std::to_string(i), "c" + std::to_string(i), 80.0 + i * 0.001,
                         [&] { return "diag.ovf i=" + std::to_string(i); });
    // Summary still emits even when min log level is Warn.
    set_log_level(LogLevel::Warn);
    nola::diag::summary();
    check(!g_log.empty() && g_log.back().find("diag.summary unique=4096") != std::string::npos &&
              g_log.back().find(" span_s=") != std::string::npos,
          "diag summary caps keys at kMaxKeys and emits under Warn");
    set_log_level(LogLevel::Info);
    nola::diag::set_enabled(false);
    nola::diag::reset();
    g_log.clear();
}

static void t_hash()
{
    check(nola::hash::xxh64("", 0) == 0xEF46DB3751D8E999ULL, "xxh64 empty vector");
    check(nola::hash::xxh64("abc", 3) == 0x44BC2CF5AD770999ULL, "xxh64 abc vector");
    check(nola::hash::xxh64((const char *)nullptr) == 0xEF46DB3751D8E999ULL, "xxh64 null cstr safe");
    nola::hash::Xxh64 h;
    h.update(nullptr, 0);
    std::string buf(100, '\0');
    for (size_t i = 0; i < buf.size(); ++i)
        buf[i] = (char)(i * 31 + 7);
    for (size_t i = 0; i < buf.size(); ++i)
        h.update(&buf[i], 1);
    check(h.digest() == nola::hash::xxh64(buf.data(), buf.size()), "xxh64 streaming 1-byte parity");
}

static void t_bye_and_reset()
{
    Bridge B;
    B.sid = "host-1";
    B.nonce = "h111";
    std::string mb;
    bool fireBye = false;
    B.mbox.on = [] { return true; };
    B.mbox.put = [](std::string) {};
    B.mbox.get = [&](std::string &s) {
        if (mb.empty())
            return false;
        s = mb;
        return true;
    };
    B.mbox.bye = [&](uint64_t &seen, std::string &bsid, bool &real) {
        if (!fireBye)
            return false;
        fireBye = false;
        ++seen;
        bsid = "s1";
        real = false;
        return true;
    };
    Bridge::LocalIn L;
    L.ok = true;
    // Two live packets with advancing t transition PeerTrack to up.
    mb = "{\"v\":2,\"t\":1.0,\"sid\":\"s1\",\"x\":10,\"y\":20,\"z\":30,\"x1\":\"#H:client,v1,b1,Medium,N1\"}";
    B.io_step(L, 10.0);
    mb = "{\"v\":2,\"t\":1.5,\"sid\":\"s1\",\"x\":11,\"y\":20,\"z\":30,\"x1\":\"#H:client,v1,b1,Medium,N1\"}";
    B.io_step(L, 10.5);
    check(B.vw[0].peer.p.state == Peer::up && B.vw[0].peer.p.live && !B.vw[0].peer.p.left,
          "bye regression: peer starts up");
    // Synthetic BYE (!real): mb_last must NOT revive peer on next tick when mb stays identical.
    fireBye = true;
    B.io_step(L, 11.0);
    check(B.vw[0].peer.p.left && !B.vw[0].peer.p.bye, "bye regression: synthetic BYE marks peer left without bye");
    B.io_step(L, 12.0);
    check(B.vw[0].peer.p.left && B.vw[0].peer.p.state == Peer::silent,
          "bye regression: stale identical mb_last keeps peer left");
    // Session reset clears p.live, has_first, NetRel, and Bridge caches.
    Bridge &gB = bridge();
    bool savedLive = gB.vw[0].peer.p.live;
    bool savedHF = gB.vw[0].peer.has_first;
    gB.vw[0].peer.p.live = true;
    gB.vw[0].peer.has_first = true;
    std::string spid = "s9/n9";
    gB.vw[0].nr.out("#J:ev9", 10.0, "#H:client,v1,b1,Medium,n9#AS:n9.1", &spid, true, "h9", 120, 40, 6, 300, false);
    gB.rneed.insert("deadbeef");
    gB.need["cafebabe"] = 10.0;
    gB.lapps["11111111"] = Bridge::LApp{"t", "11111111", "{}", 10.0, 10.0};
    gB.rapps["22222222"] = Bridge::RApp{"p", 10.0};
    gB.put_text = "abc";
    gB.put_h = "12345678";
    gB.my_x1 = "#H:host";
    gB.vx1.push_back("#H:host");
    gB.proto_err = "old err";
    coop_session_reset();
    check(!gB.vw[0].peer.p.live && !gB.vw[0].peer.has_first, "coop_session_reset clears live and has_first");
    check(!gB.vw[0].nr.has_pid && gB.vw[0].nr.p.empty() && gB.vw[0].nr.seen.empty() && gB.vw[0].x1_idx.empty(),
          "coop_session_reset clears NetRel and x1_idx");
    check(gB.rneed.empty() && gB.need.empty() && gB.lapps.empty() && gB.rapps.empty() && gB.put_text.empty() &&
              gB.put_h.empty() && gB.my_x1.empty() && gB.vx1.empty() && gB.proto_err.empty(),
          "coop_session_reset clears Bridge caches");
    // Leave -> rejoin must not leave a stale left=true that aborts the join as host_left.
    gB.vw[0].peer.p.state = Peer::up;
    gB.vw[0].peer.p.left = false;
    coop_session_reset();
    check(gB.vw[0].peer.p.left && gB.vw[0].peer.p.local, "coop_session_reset: local leave marks left+local");
    gB.vw[0].peer.bye_has = true;
    gB.vw[0].peer.bye_sid = "oldsid";
    coop_session_begin();
    check(!gB.vw[0].peer.p.left && !gB.vw[0].peer.p.local && !gB.vw[0].peer.p.bye &&
              gB.vw[0].peer.p.state == Peer::none && !gB.vw[0].peer.bye_has && gB.vw[0].peer.bye_sid.empty(),
          "coop_session_begin clears the previous session's left/local/bye state");
    gB.vw[0].peer.p.live = savedLive;
    gB.vw[0].peer.has_first = savedHF;

    // W2.7: view 0 empty must NOT starve views 1..nv-1, and chv must OR into io_step return value.
    Bridge M;
    M.sid = "hub-starve";
    M.nonce = "hh01";
    Roster mr;
    mr.on = true;
    mr.max = 3;
    mr.seq = 1;
    M.mbox.roster = [&](Roster &r) {
        r = mr;
        return true;
    };
    M.mbox.on = [] { return true; };
    M.mbox.put = [](std::string) {};
    M.mbox.get = [](std::string &) { return false; }; // view 0 empty!
    bool v1new = true, v2new = true;
    M.mbox.vget = [&](int v, std::string &s) {
        if (v == 1 && v1new)
        {
            v1new = false;
            s = "{\"v\":2,\"pid\":2,\"sid\":\"c2\",\"f\":1,\"t\":2.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"#H:client,v1,b1,"
                "Medium,nn2#K:v1ok\"}";
            return true;
        }
        if (v == 2 && v2new)
        {
            v2new = false;
            s = "{\"v\":2,\"pid\":3,\"sid\":\"c3\",\"f\":1,\"t\":3.0,\"x\":4,\"y\":5,\"z\":6,\"x1\":\"#H:client,v1,b1,"
                "Medium,nn3#K:v2ok\"}";
            return true;
        }
        return false;
    };
    bool mchg = M.io_step(L, 20.0);
    check(mchg && !M.vw[0].snap.ok && M.vw[1].snap.ok && M.vw[2].snap.ok && M.vw[1].snap.sid == "c2" &&
              M.vw[2].snap.sid == "c3",
          "W2.7 io_step processes views 1..nv-1 when view 0 is empty and ORs chv");
    bool mchg2 = M.io_step(L, 20.1);
    check(!mchg2, "W2.7 io_step returns false when no view changed");
}

static void t_w43_parser_and_idx()
{
    // Single-pass parse_snap with escaped quotes, nested objects/arrays containing decoy keys, and apps slice.
    std::string js =
        "{\"v\":2,\"sid\":\"s\\\"1\",\"t\":12.5,\"x\":1.0,\"y\":2.0,\"z\":3.0,"
        "\"extra\":{\"x\":999,\"v\":9,\"nested\":[{\"z\":888},\"str}with]brackets\\\"\"]},"
        "\"apps\":[{\"a\":\"deadbeef\",\"mesh\":\"@x\",\"parts\":\"p1;p2\",\"mats\":\"\",\"statics\":\"\"}],"
        "\"npcs\":[{\"id\":\"n1\",\"x\":777,\"y\":666,\"z\":555}],"
        "\"x1\":\"leadW#H:host,v1,b1,Medium,n1#AB1:val1#low:val2\",\"pid\":2}";
    Snap s;
    std::string_view apps_slice;
    size_t x1b = 0, x1e = 0;
    bool ok = parse_snap(js, s, &apps_slice, &x1b, &x1e);
    check(ok && s.v == 2 && s.sid == "s\\\"1" && s.x == 1.0 && s.y == 2.0 && s.z == 3.0 && s.pid == 2 && s.has_pos,
          "W4.3 parse_snap handles escapes, nested values, and trailing keys");
    auto apps = parse_apps_slice(apps_slice);
    check(apps.size() == 1 && apps[0].a == "deadbeef" && apps[0].parts == "p1;p2",
          "W4.3 parse_snap apps_slice -> parse_apps_slice");
    check(x1e > x1b && js.substr(x1b, x1e - x1b) == s.x1raw, "W4.3 parse_snap records exact x1 bounds");

    // rpart via x1_idx for standard tags and fallback to x1_first for non-standard tags.
    Bridge &B = bridge();
    coop_session_reset();
    bool ch = false;
    B.take_in("{\"v\":2,\"sid\":\"rp1\",\"t\":1.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"W0#H:host,v1,b1,Medium,nx1#AB1:"
              "hello#low:fallback\"}",
              100.0, ch);
    B.take_in("{\"v\":2,\"sid\":\"rp1\",\"t\":2.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"W0#H:host,v1,b1,Medium,nx1#AB1:"
              "hello#low:fallback\"}",
              100.1, ch);
    std::string v1, v2, v3;
    check(rpart("AB1", v1) && v1 == "hello", "W4.3 rpart standard tag via x1_idx");
    check(rpart("low", v2) && v2 == "fallback", "W4.3 rpart non-standard tag falls back to x1_first");
    check(rpart("@W", v3) && v3 == "W0", "W4.3 rpart @W lead");
    coop_session_reset();

    // NetRel simultaneous mx expiry deterministic ordering by insertion order `o`.
    NetRel nr;
    std::vector<std::string> nrlogs;
    nr.logs = &nrlogs;
    std::string pid = "sp/nn";
    nr.out("#J:z_first|a_second|m_third", 1.0, "#H:c,v,b,M,nn#AS:nn.1", &pid, true, "hh", 10.0, 40, 6, 300, false);
    nrlogs.clear();
    nr.out("", 20.0, "#H:c,v,b,M,nn#AS:nn.1", &pid, true, "hh", 10.0, 40, 6, 300, false);
    check(nrlogs.size() >= 3 && nrlogs[0].find("J=z_first") != std::string::npos &&
              nrlogs[1].find("J=a_second") != std::string::npos && nrlogs[2].find("J=m_third") != std::string::npos,
          "W4.3 NetRel simultaneous expiry sorted deterministically by o");
}

static void t_io_atomic(const std::wstring &dir)
{
    std::wstring p = dir + L"atomic_save.bin";
    std::string back;
    check(write_bin(p, std::string("first"), true) && read_bin(p, back) && back == "first",
          "atomic save write creates the file");
    check(write_bin(p, std::string("second-longer"), true) && read_bin(p, back) && back == "second-longer",
          "atomic save write replaces the file");
    check(!file_exists(p + L".tmp"), "atomic save write leaves no temp after success");
    HANDLE hold = CreateFileW(p.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(hold != INVALID_HANDLE_VALUE, "atomic save replace test holds the file");
    bool replaced = write_bin(p, std::string("third"), true);
    uint32_t err = last_io_error();
    CloseHandle(hold);
    check(!replaced && err != 0, "atomic save replace fails while the target is held open and preserves error");
    check(read_bin(p, back) && back == "second-longer", "failed atomic replace keeps the previous file");
    WIN32_FIND_DATAW fd{};
    HANDLE fh = FindFirstFileW((p + L".*.tmp").c_str(), &fd);
    check(fh == INVALID_HANDLE_VALUE, "failed atomic replace leaves no temp file");
    if (fh != INVALID_HANDLE_VALUE)
        FindClose(fh);
    DeleteFileW((p + L".tmp").c_str());
    DeleteFileW(p.c_str());
}

static void t_nola_fs_atomic(const std::wstring &dir)
{
    namespace fs = std::filesystem;
    const std::wstring sub = dir + L"nola_fs\\";
    CreateDirectoryW(sub.c_str(), nullptr);
    const std::wstring p = sub + L"out.bin";
    const std::string first = "first-payload";
    const std::string second = "second-longer-payload";
    std::string back;
    check(nola::fs::write_atomic(p, std::string_view(first), {.durable = true, .replace = true, .createDirs = true}) &&
              read_bin(p, back) && back == first,
          "nola fs durable write creates the file with exact bytes");
    check(nola::fs::write_atomic(p, std::string_view(second)) && read_bin(p, back) && back == second,
          "nola fs replace overwrites an existing file");
    WIN32_FIND_DATAW fd{};
    HANDLE fh = FindFirstFileW((sub + L"*.tmp").c_str(), &fd);
    check(fh == INVALID_HANDLE_VALUE, "nola fs write leaves no temp file behind");
    if (fh != INVALID_HANDLE_VALUE)
        FindClose(fh);
    unsigned long ec = 0;
    check(!nola::fs::write_atomic(p, std::string_view("refused"), {.replace = false, .lastErr = &ec}) &&
              ec == ERROR_ALREADY_EXISTS && read_bin(p, back) && back == second,
          "nola fs replace=false refuses an existing file and keeps it");
    check(!nola::fs::write_atomic(std::wstring(), std::string_view("x"), {.lastErr = &ec}) &&
              ec == ERROR_INVALID_PARAMETER,
          "nola fs rejects an empty destination path");
    auto rejectAll = [](const std::wstring &, std::span<const uint8_t>) { return false; };
    check(!nola::fs::write_atomic(p, std::string_view(first), {.postCheck = rejectAll, .lastErr = &ec}) &&
              ec == ERROR_INVALID_DATA,
          "nola fs reports a failed post-move check as ERROR_INVALID_DATA");
    check(nola::fs::write_atomic(p, std::string_view(first), {.postCheck = &nola::fs::verify_fnv64_readback}) &&
              read_bin(p, back) && back == first,
          "nola fs fnv readback verify accepts the written bytes");

    const std::wstring bridge = sub + L"bridge\\";
    const std::wstring mirror = sub + L"mirror\\";
    CreateDirectoryW(bridge.c_str(), nullptr);
    CreateDirectoryW(mirror.c_str(), nullptr);
    const std::wstring savFile = mirror + L"taken.sav";
    const std::wstring localFile = bridge + L"taken.txt";
    const std::string mirrorBytes = "mirror-payload";
    const auto now = fs::file_time_type::clock::now();
    check(nola::fs::write_atomic(savFile, std::string_view(mirrorBytes)), "restore test writes the mirror save");
    fs::last_write_time(savFile, now - std::chrono::hours(1));
    HANDLE hz =
        CreateFileW(localFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(hz != INVALID_HANDLE_VALUE, "restore test creates a 0-byte local file");
    if (hz != INVALID_HANDLE_VALUE)
        CloseHandle(hz);
    fs::last_write_time(localFile, now);
    s2m_vault::cloud::RestoreReport rep = s2m_vault::cloud::restore_from_mirror(fs::path(bridge), fs::path(mirror));
    check(rep.restored == 1 && rep.skipped == 0 && read_bin(localFile, back) && back == mirrorBytes,
          "restore rewrites a 0-byte local file even when its mtime is newer");
    const std::string localBytes = "local-newer";
    check(nola::fs::write_atomic(localFile, std::string_view(localBytes)),
          "restore test writes a non-empty local file");
    fs::last_write_time(localFile, now);
    rep = s2m_vault::cloud::restore_from_mirror(fs::path(bridge), fs::path(mirror));
    check(rep.skipped == 1 && rep.restored == 0 && read_bin(localFile, back) && back == localBytes,
          "restore keeps a non-empty local file that is newer than the mirror");

    for (const std::wstring &f : {p, localFile, savFile})
        DeleteFileW(f.c_str());
    RemoveDirectoryW(bridge.c_str());
    RemoveDirectoryW(mirror.c_str());
    RemoveDirectoryW(sub.c_str());
}

static void t_csave()
{
    using namespace csx;
    check(want(true, false, Store::normal, Store::coop) == Store::coop, "csave menu wants coop");
    check(want(true, false, Store::coop, Store::normal) == Store::normal, "csave menu wants normal");
    check(want(false, true, Store::coop, Store::coop) == Store::normal, "csave flag off -> normal");
    check(want(true, true, Store::normal, Store::coop) == Store::normal, "csave override wins");
    check(want(true, true, Store::coop, Store::normal) == Store::coop, "csave override coop");
    Probe p;
    p.objs = true;
    p.paths_match = true;
    p.campaigns = 2;
    check(safe(p) == Block::ok, "csave safe ok");
    Probe q = p;
    q.pending = true;
    q.objs = false;
    check(safe(q) == Block::pending, "csave pending first");
    q = p;
    q.objs = false;
    check(safe(q) == Block::noobj, "csave no objects");
    q = p;
    q.paths_match = false;
    check(safe(q) == Block::mismatch, "csave mismatch");
    q = p;
    q.campaigns = 0;
    check(safe(q) == Block::nologin, "csave before login read");
    q = p;
    q.write_again = 1;
    check(safe(q) == Block::writing, "csave write again");
    q = p;
    q.writing = 1;
    q.pawn = true;
    check(safe(q) == Block::writing, "csave writing before world");
    q = p;
    q.pawn = true;
    check(safe(q) == Block::world, "csave world loaded");
    std::wstring o;
    check(coop_path(L"SaveGames\\", L"SaveGamesNOLA", o) && o == L"SaveGamesNOLA\\", "csave coop path");
    check(coop_path(L"SaveGames/", L"NOLA", o) && o == L"NOLA/", "csave keeps separator");
    check(coop_path(L"SaveGames", L"NOLA", o) && o == L"NOLA\\", "csave default separator");
    check(!coop_path(L"SaveGames\\", L"savegames", o) && o.empty(), "csave same as normal refused");
    check(!coop_path(L"SaveGames\\", L"", o), "csave empty refused");
    check(!coop_path(L"SaveGames\\", L"..", o), "csave dotdot refused");
    check(!coop_path(L"SaveGames\\", L"a\b", o), "csave backslash refused");
    check(!coop_path(L"SaveGames\\", L"a/b", o), "csave slash refused");
    check(!coop_path(L"SaveGames\\", L"C:x", o), "csave colon refused");
    check(!coop_path(L"SaveGames\\", L"x.", o), "csave trailing dot refused");
    check(!coop_path(L"SaveGames\\", L" x", o), "csave leading space refused");
    check(!coop_path(L"SaveGames\\", L"x\x00e7", o), "csave non ascii refused");
    check(!coop_path(L"SaveGames\\", std::wstring(49, L'a'), o), "csave too long refused");
    check(coop_path(L"SaveGames\\", std::wstring(48, L'a'), o), "csave 48 ok");
    check(!coop_path(L"\\", L"NOLA", o), "csave empty normal refused");
    check(folder_of(L"SaveGamesNOLA\\\\") == L"SaveGamesNOLA", "csave folder strips separators");
    check(same_ci(L"SaveGamesNOLA", L"savegamesnola") && !same_ci(L"a", L"ab"), "csave case compare");
}

static void t_flag_atomics_and_reentry()
{
    Flag fi_t("test_atomic_i"), fd_t("test_atomic_d"), fs_t("test_atomic_s");
    fset("test_atomic_i", Val::I(42), "t");
    fset("test_atomic_d", Val::F(3.5), "t");
    fset("test_atomic_s", Val::S("12.5"), "t");
    check(fi_t.i() == 42 && fi_t.d() == 42.0, "Flag atomic int mirror");
    check(fd_t.i() == 3 && fd_t.d() == 3.5, "Flag atomic double mirror");
    check(fs_t.i() == 12 && fs_t.d() == 12.5 && fs_t.s() == "12.5", "Flag atomic numeric-string mirror + locked s()");
    int nested_seen = 0;
    bool added = false;
    on_flag(Mod::x0, "test_reentry_a", [&](const std::string &, const Val &, const Val &after) {
        if (!added)
        {
            added = true;
            on_flag(Mod::x0, "test_reentry_b", [&](const std::string &, const Val &, const Val &) { ++nested_seen; });
        }
        fset("test_reentry_b", after, "nested");
    });
    fset("test_reentry_a", Val::I(7), "t");
    check(nested_seen == 1 && Flag("test_reentry_b").i() == 7,
          "on_flag fires outside lock and handles re-entrant fset/on_flag");

    // Wave T2: Flag::on() parity with fon() + flags_reset() epoch rebinding
    Flag f_on_i("test_on_i"), f_on_f1("test_on_f1"), f_on_f15("test_on_f15"), f_on_s("test_on_s"),
        f_on_nil("test_on_nil"), f_on_def1("test_on_def1", int64_t{1});
    fset("test_on_i", Val::I(1), "t");
    fset("test_on_f1", Val::F(1.0), "t");
    fset("test_on_f15", Val::F(1.5), "t");
    fset("test_on_s", Val::S("1"), "t");
    check(f_on_i.on() && fon("test_on_i"), "Flag::on() true for int 1");
    check(f_on_f1.on() && fon("test_on_f1"), "Flag::on() true for float 1.0");
    check(!f_on_f15.on() && !fon("test_on_f15"), "Flag::on() false for float 1.5 (matches fon)");
    check(!f_on_s.on() && !fon("test_on_s"), "Flag::on() false for string \"1\" (matches fon)");
    check(!f_on_nil.on() && !fon("test_on_nil"), "Flag::on() false for unset nil");
    check(f_on_def1.on(), "Flag::on() respects explicit int64_t(1) default when nil");

    static const Flag f_epoch_test{"test_epoch_rebind", int64_t{9}};
    fset("test_epoch_rebind", Val::I(77), "t");
    check(f_epoch_test.i() == 77, "static Flag reads 77 before flags_reset()");
    flags_reset();
    load_default_tables(flags(), nullptr);
    check(f_epoch_test.i() == 9, "static Flag falls back to default after flags_reset()");
    fset("test_epoch_rebind", Val::I(123), "t");
    check(f_epoch_test.i() == 123, "static Flag rebinds to new FlagEnt after flags_reset()");
}

static void rm_tree_test(const std::wstring &root)
{
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            std::wstring nm(fd.cFileName);
            if (nm == L"." || nm == L"..")
                continue;
            std::wstring full = root + L"\\" + nm;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                rm_tree_test(full);
            else
                DeleteFileW(full.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(root.c_str());
}

static bool run_pack_cmd(const std::wstring &cmdline)
{
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring cl = cmdline;
    if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return rc == 0;
}

static void t_overlay(const std::wstring &dir)
{
    using namespace x0::overlay;

    // 1. pak_sig unit tests + content-hash canonical test vector + overlay schemas
    check(compute_pak_sig({}) == "vanilla", "overlay pak_sig empty -> vanilla");
    check(compute_pak_sig({{"zzzzzz_Nola_P.pak", 1234}, {"sub/zzzzzz_nola_patch.pak", 55}, {"readme.txt", 10}}) ==
              "vanilla",
          "overlay pak_sig only NOLA paks & non-paks -> vanilla");
    const std::string canonZero = "a.pak|123|0000000000000000\nb/c.pak|456|0000000000000000\n";
    const std::string expectZero = "7ADB988E5638E097";
    check(nola::hash::hex64(nola::hash::xxh64(canonZero.data(), canonZero.size(), 0)) == expectZero,
          "overlay pak_sig xxh64 pinned literal (zero content hash)");
    check(compute_pak_sig({{"a.pak", 123}, {"b/c.pak", 456}}) == expectZero,
          "overlay pak_sig default content_xxh64=0 vector");
    const std::string aBytes(123, 'x');
    const std::string bcBytes(456, 'y');
    const uint64_t hA = nola::hash::xxh64(aBytes.data(), aBytes.size(), 0);
    const uint64_t hBC = nola::hash::xxh64(bcBytes.data(), bcBytes.size(), 0);
    const std::string canonContent =
        "a.pak|123|" + nola::hash::hex64(hA) + "\nb/c.pak|456|" + nola::hash::hex64(hBC) + "\n";
    const std::string expect_vec = nola::hash::hex64(nola::hash::xxh64(canonContent.data(), canonContent.size(), 0));
    const std::string got_vec = compute_pak_sig({{"a.pak", 123, hA}, {"b/c.pak", 456, hBC}});
    check(got_vec == expect_vec && got_vec.size() == 16, "overlay pak_sig content-hashed vector " + got_vec);
    const std::string altBytes(123, 'z');
    const uint64_t hAlt = nola::hash::xxh64(altBytes.data(), altBytes.size(), 0);
    check(compute_pak_sig({{"a.pak", 123, hAlt}, {"b/c.pak", 456, hBC}}) != expect_vec,
          "overlay pak_sig equal-size pak different content produces distinct pak_sig");
    const std::string got_norm = compute_pak_sig({
        {"B\\C.PAK", 456, hBC},
        {"zzzzzz_Nola_P.pak", 99999, 1},
        {"sub\\zzzzzz_nola_compat.pak", 777, 2},
        {"A.pak", 123, hA},
        {"notes.txt", 42, 3},
    });
    check(got_norm == expect_vec, "overlay pak_sig normalizes case/slashes, sorts, excludes zzzzzz*_nola*");
    // 1b. NOLA pak_meta.txt contract (written by tools/gen_pak.py, checked at startup)
    {
        const PakMeta ok = parse_nola_pak_meta("pak_schema=2\ns2p_folded=1\nloot_body_proto=1\nnode_count=138566\n"
                                               "file_count=19\nstatic_sha16=0123456789abcdef\n");
        check(ok.schema == 2 && ok.s2p_folded && ok.loot_body_proto && ok.node_count == 138566 && ok.file_count == 19 &&
                  ok.static_sha16 == "0123456789abcdef",
              "pak_meta parses the full schema-2 contract");
        check(parse_nola_pak_meta("").schema == 0, "pak_meta missing text -> schema 0");
        check(parse_nola_pak_meta("garbage without separator\n").schema == 0, "pak_meta corrupt line -> schema 0");
        check(parse_nola_pak_meta("pak_schema=zzz\nnode_count=12x\n").schema == 0 &&
                  parse_nola_pak_meta("pak_schema=zzz\nnode_count=12x\n").node_count == 0,
              "pak_meta malformed numbers are ignored, not fatal");
        const PakMeta crlf = parse_nola_pak_meta("\r\n  # comment\r\n pak_schema = 1 \r\n");
        check(crlf.schema == 1 && !crlf.s2p_folded, "pak_meta tolerates CRLF, spaces and comments");
        check(is_nola_pak_meta_path("Stalker2/Content/NOLA/pak_meta.txt") &&
                  is_nola_pak_meta_path("../../../Stalker2\\Content\\NOLA\\PAK_META.TXT") &&
                  is_nola_pak_meta_path("/Stalker2/Content/NOLA/pak_meta.txt") &&
                  !is_nola_pak_meta_path("Stalker2/Content/NOLA/flags.tsv"),
              "pak_meta path matcher normalizes mount prefix, slashes and case");
        check(is_nola_self_pak("zzzzzz_nola_zmod_p.pak") && !is_nola_self_pak("zzzzzz_zmod.pak"),
              "zMod pak is recognised as a self pak only with the zzzzzz_*nola prefix");
        const ModPakMeta mz = parse_nola_mod_pak_meta("pak_schema=2\nmod_delta=1\npak_sig=ABC123\n"
                                                      "quest_input_sha16=0123456789abcdef\ndelta_nodes=7\n"
                                                      "delta_factions=3\n");
        check(mz.schema == 2 && mz.mod_delta && mz.pak_sig == "ABC123" && mz.quest_input_sha16 == "0123456789abcdef" &&
                  mz.delta_nodes == 7 && mz.delta_factions == 3,
              "mod_pak_meta parses the full schema-2 contract");
        check(std::string(mod_pak_stale_why(mz, "abc123")).empty(),
              "mod_pak_meta matching pak sig (case-insensitive) is current");
        check(std::string(mod_pak_stale_why(mz, "def456")) == "stale_pak_sig",
              "mod_pak_meta pak sig mismatch -> stale_pak_sig");
        check(std::string(mod_pak_stale_why(mz, "vanilla")) == "stale_pak_sig" &&
                  std::string(mod_pak_stale_why(mz, "")) == "stale_pak_sig",
              "mod_pak_meta vanilla or empty active sig -> stale_pak_sig");
        check(std::string(mod_pak_stale_why(ModPakMeta{}, "abc123")) == "no_meta",
              "mod_pak_meta missing meta -> no_meta");
        const ModPakMeta older = parse_nola_mod_pak_meta("pak_schema=1\npak_sig=abc123\n");
        check(std::string(mod_pak_stale_why(older, "abc123")) == "stale_schema",
              "mod_pak_meta older schema -> stale_schema");
        check(std::string(mod_pak_stale_why(mz, "def456", 2, "0123456789abcdef")).empty(),
              "mod_pak_meta unrelated pak_sig change stays current when manifest quest sha matches");
        check(std::string(mod_pak_stale_why(mz, "def456", 2, "fedcba9876543210")) == "stale_pak_sig",
              "mod_pak_meta mismatched manifest quest sha -> stale_pak_sig");
        check(std::string(mod_pak_stale_why(mz, "def456")) == "stale_pak_sig",
              "mod_pak_meta empty manifest quest sha -> stale_pak_sig");
        check(std::string(mod_pak_stale_why(mz, "vanilla", 2, "0123456789abcdef")) == "stale_pak_sig",
              "mod_pak_meta vanilla stays stale even with matching manifest quest sha");
        check(parse_pack_manifest_quest_sha16("pak_sig=def456\nquest_input_sha16=0123456789abcdef\n") ==
                  "0123456789abcdef",
              "pack_manifest parses quest_input_sha16");
        check(is_nola_mod_pak_meta_path("Stalker2/Content/NOLA/mod_pak_meta.txt") &&
                  is_nola_mod_pak_meta_path("../../../Stalker2\\Content\\NOLA\\MOD_PAK_META.TXT") &&
                  !is_nola_mod_pak_meta_path("Stalker2/Content/NOLA/pak_meta.txt"),
              "mod_pak_meta path matcher is distinct from pak_meta and normalizes case/separators");
    }
    check(schema_for("mod_meta.tsv").mode == Mode::KeyedTsv && schema_for("mod_meta.tsv").key_cols == 2 &&
              !schema_for("mod_meta.tsv").has_header,
          "11B schema_for mod_meta.tsv");
    {
        const Schema pa = schema_for("pup_actions.tsv");
        check(pa.mode == Mode::KeyedTsv && pa.key_cols == 2 && pa.has_header,
              "11B schema_for pup_actions.tsv keys on (match, fam)");
    }
    for (const char *pupTbl : {"pup_wshot_anim.tsv", "pup_wreload_anim.tsv"})
        check(schema_for(pupTbl).mode == Mode::KeyedTsv && schema_for(pupTbl).key_cols == 1 &&
                  schema_for(pupTbl).has_header,
              std::string("11B schema_for ") + pupTbl);

    // 2. Deny-list tests
    check(is_denied("flags.tsv") && is_denied("mc_tags.tsv") && is_denied("nola_runtime.tsv") && is_denied("FLAGS.TSV"),
          "overlay deny-list covers core tables");
    check(!is_denied("weapons_main.tsv") && !is_denied("s2u_b164.tsv"), "overlay allows game data tables");
    {
        std::string out;
        check(!apply_overlay("flags.tsv", "key\ttype\nfoo\ti\n", "#replace\nhacked\n", out) &&
                  out == "key\ttype\nfoo\ti\n",
              "overlay refuses flags.tsv even with #replace");
        check(!apply_overlay("mc_tags.tsv", "k1\tt\tv\nsH\ts\tx\n", "k1\tt\tv\nsH\ts\ty\n", out) &&
                  out == "k1\tt\tv\nsH\ts\tx\n",
              "overlay refuses mc_tags.tsv");
        check(!apply_overlay("nola_runtime.tsv", "kind\tname\n", "kind\tname\nfile\tx\n", out) && out == "kind\tname\n",
              "overlay refuses nola_runtime.tsv");
    }

    // 3. Mode 1: d1_eav upsert + duplicate prevention + exact/subtree tombstone
    {
        const std::string base = "k1\tk2\tt\tv\n"
                                 "sSK_AK74\ti1\tf\t23.0\n"
                                 "sSK_AK74\ti2\tf\t1.0\n"
                                 "sSK_AK74\ti3\tf\t3000.0\n"
                                 "sSK_M16\ti1\tf\t25.0\n"
                                 "sSK_M16\ti2\tf\t1.2\n";
        const std::string patch = "# comment\n"
                                  "k1\tk2\tt\tv\n"
                                  "sSK_AK74\ti1\tf\t31.5\n"
                                  "-sSK_AK74\ti2\n"
                                  "-sSK_M16\n"
                                  "sMod_SVD\ti1\tf\t85.0\n";
        std::string out;
        check(apply_overlay("weapons_main.tsv", base, patch, out), "overlay d1_eav applies");
        std::vector<TsvRow> rows;
        std::string err;
        check(tsv_d1_text(out, rows, &err), "overlay d1_eav output valid for tsv_parse: " + err);
        check(rows.size() == 3 && rows[0].key[0] == "SK_AK74" && rows[0].key[1] == "1" && rows[0].v == "31.5" &&
                  rows[1].key[0] == "SK_AK74" && rows[1].key[1] == "3" && rows[1].v == "3000.0" &&
                  rows[2].key[0] == "Mod_SVD" && rows[2].key[1] == "1" && rows[2].v == "85.0",
              "overlay d1_eav upsert, exact delete, subtree delete, insert");
        std::string replOut;
        check(apply_overlay("weapons_main.tsv", base, "#replace\nk1\tk2\tt\tv\nsOnly\ti1\tf\t9.0\n", replOut) &&
                  replOut == "k1\tk2\tt\tv\nsOnly\ti1\tf\t9.0\n",
              "overlay #replace overrides d1_eav");
        // nat_abilities.tsv: a regenerated table replaces the built-in one (rows a modpack invalidated go),
        // a partial mod table still upserts.
        const std::string abBase = "k1\tk2\tk3\tt\tv\n"
                                   "ssummon\tsFaustSummon\tsab\ts\tFaust_CombatSummonAbility\n"
                                   "ssummon\tsPseudoDogCombatSummon\tsab\ts\tCombatSummonAbility_PseudoDog\n";
        std::string abOut;
        check(apply_overlay("nat_abilities.tsv", abBase,
                            "#replace\nk1\tk2\tk3\tt\tv\nssummon\tsFaustSummon\tsab\ts\tFaust_CombatSummonAbility\n",
                            abOut) &&
                  abOut == "k1\tk2\tk3\tt\tv\nssummon\tsFaustSummon\tsab\ts\tFaust_CombatSummonAbility\n",
              "regenerated nat_abilities.tsv replaces the built-in rows");
        check(apply_overlay("nat_abilities.tsv", abBase, "k1\tk2\tk3\tt\tv\nssummon\tsModClone\tsab\ts\tModSummon\n",
                            abOut) &&
                  abOut.find("sFaustSummon") != std::string::npos &&
                  abOut.find("sPseudoDogCombatSummon") != std::string::npos &&
                  abOut.find("sModClone") != std::string::npos,
              "partial nat_abilities.tsv upserts and keeps the built-in rows");
    }

    // 4. Mode 2: keyed_tsv (1-col headerless, 1-col with header, 2-col headerless)
    {
        std::string out;
        check(apply_overlay("s2u_kit.tsv", "A918D\t85\nBandage\t2\nMedkit\t2\n", "Bandage\t5\n-Medkit\nModItem\t1\n",
                            out) &&
                  out == "A918D\t85\nBandage\t5\nModItem\t1\n",
              "overlay keyed_tsv 1-col headerless upsert + tombstone");

        const std::string dropBase = "sid\tmesh\tmax_stack\tkind\nA012A\tM1\t900\tAmmo\nA012D\tM2\t900\tAmmo\n";
        const std::string dropPatch =
            "sid\tmesh\tmax_stack\tkind\nA012A\tM1_NEW\t500\tAmmo\n-A012D\nModAmmo\tMM\t300\tAmmo\n";
        check(apply_overlay("s2u_drop.tsv", dropBase, dropPatch, out) &&
                  out == "sid\tmesh\tmax_stack\tkind\nA012A\tM1_NEW\t500\tAmmo\nModAmmo\tMM\t300\tAmmo\n",
              "overlay keyed_tsv 1-col with header preserves header + upsert + delete");

        const std::string detBase = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                                    "Echo\tEcho\t5000\t230\t230\n"
                                    "Gilka\tGilka\t10000\t250\t100\n";
        const std::string detPatch = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                                     "Gilka\tGilka\t15000\t400\t100\n"
                                     "ModDet\tVeles\t20000\t500\t300\n";
        check(apply_overlay("s2u_detector.tsv", detBase, detPatch, out) &&
                  out == "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                         "Echo\tEcho\t5000\t230\t230\n"
                         "Gilka\tGilka\t15000\t400\t100\n"
                         "ModDet\tVeles\t20000\t500\t300\n",
              "overlay keyed_tsv s2u_detector.tsv preserves header + upserts");

        const std::string b164Base = "add\tNodeA\n"
                                     "add\tNodeB\n"
                                     "rem\tNodeA\t00000000000000000000000000000001\n"
                                     "rem\tNodeC\t00000000000000000000000000000002\n";
        const std::string b164Patch = "-add\tNodeA\n"
                                      "rem\tNodeA\tFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF\n"
                                      "-rem\tNodeC\n"
                                      "add\tModNode\n";
        check(apply_overlay("s2u_b164.tsv", b164Base, b164Patch, out) &&
                  out == "add\tNodeB\nrem\tNodeA\tFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF\nadd\tModNode\n",
              "overlay keyed_tsv 2-col (s2u_b164.tsv) keys on (col0, col1)");
    }

    // 4b. pup_actions.tsv keys on (match, fam): per-family rows stack, same family upserts, headers widen
    {
        std::string out;
        const std::string paHdr = "match\tfam\ttarget\tslot\tdur\tmode\tlayer\n";
        const std::string paHdrLegacy = "match\tfam\ttarget\tslot\tdur\n";
        const std::string paAr = "MG_down\tar\t/CoolMod/AS_tp_down_ar.AS_tp_down_ar\t\t0.0\tonce\tfull\n";
        const std::string paPt = "MG_down\tpt\t/CoolMod/AS_tp_down_pt.AS_tp_down_pt\t\t0.0\tonce\tfull\n";
        const std::string paAr5 = "MG_down\tar\t/CoolMod/AS_tp_down_ar.AS_tp_down_ar\t\t0.0\n";
        const std::string paPt5 = "MG_down\tpt\t/CoolMod/AS_tp_down_pt.AS_tp_down_pt\t\t0.0\n";

        check(apply_overlay("pup_actions.tsv", paHdr + paAr, paHdr + paPt, out) && out == paHdr + paAr + paPt,
              "overlay pup_actions.tsv keeps both fam rows for one match");

        const std::string paUpsert =
            paHdr + "MG_down\tar\t/CoolMod/AS_tp_down_ar_v2.AS_tp_down_ar_v2\t\t0.0\thold\tupper\n-MG_down\tpt\n";
        check(apply_overlay("pup_actions.tsv", paHdr + paAr + paPt, paUpsert, out) &&
                  out == paHdr + "MG_down\tar\t/CoolMod/AS_tp_down_ar_v2.AS_tp_down_ar_v2\t\t0.0\thold\tupper\n",
              "overlay pup_actions.tsv upserts (match, fam) in place and tombstones only that fam");

        // 7-col v2 patch over a 5-col v1 base: no duplicate header row, header promotes to v2
        check(apply_overlay("pup_actions.tsv", paHdrLegacy + paAr5, paHdr + paPt, out) && out == paHdr + paAr5 + paPt,
              "overlay pup_actions.tsv v2 header over v1 base promotes header without a duplicate row");

        // 5-col v1 patch over a 7-col v2 base: header stays v2, patch header is not emitted as data
        check(apply_overlay("pup_actions.tsv", paHdr + paAr, paHdrLegacy + paPt5, out) && out == paHdr + paAr + paPt5,
              "overlay pup_actions.tsv v1 header over v2 base keeps v2 header and emits no header row");
    }

    // 5. Mode 3: line_set
    {
        std::string out;
        check(apply_overlay("s2c_skip.txt", "CutA\nCutB\nCutC\n", "CutB\n-CutA\nCutD\n", out) &&
                  out == "CutB\nCutC\nCutD\n",
              "overlay line_set dedupe + tombstone + append");
    }

    // 6. Mode 4: full_replace + append_indexed (loot_sids.tsv & s2u_vendor.tsv)
    {
        std::string out;
        check(
            apply_overlay("s2u_qobj.tsv", "guid\tquest\tnode\nG1\tQ1\tN1\n", "guid\tquest\tnode\nG2\tQ2\tN2\n", out) &&
                out == "guid\tquest\tnode\nG2\tQ2\tN2\n",
            "overlay full_replace replaces positional/multi-row table");

        const std::string lootBase = "k1\tt\tv\ni1\ts\tA012A\ni2\ts\tA012D\n";
        const std::string lootPatch = "k1\tt\tv\ni1\ts\tA012D\ni2\ts\tModItem1\ni3\ts\tModItem2\n";
        check(apply_overlay("loot_sids.tsv", lootBase, lootPatch, out) &&
                  out == "k1\tt\tv\ni1\ts\tA012A\ni2\ts\tA012D\ni3\ts\tModItem1\ni4\ts\tModItem2\n",
              "overlay append_indexed loot_sids appends sequential iN and dedupes");
        std::vector<TsvRow> lrows;
        std::string lerr;
        check(tsv_d1_text(out, lrows, &lerr) && lrows.size() == 4, "overlay append_indexed loot_sids passes tsv_parse");

        const std::string vendBase = "k1\tk2\tk3\tt\tv\n"
                                     "sn\t\t\ti\t1\n"
                                     "srows\ti1\ti1\ti\t100\n"
                                     "srows\ti1\ti2\ti\t200\n"
                                     "srows\ti1\ti3\ti\t300\n"
                                     "srows\ti1\ti4\ts\ttrader\n"
                                     "srows\ti1\ti5\ts\tSidorovich\n";
        const std::string vendPatch = "k1\tk2\tk3\tt\tv\n"
                                      "sn\t\t\ti\t1\n"
                                      "srows\ti1\ti1\ti\t400\n"
                                      "srows\ti1\ti2\ti\t500\n"
                                      "srows\ti1\ti3\ti\t600\n"
                                      "srows\ti1\ti4\ts\tmedic\n"
                                      "srows\ti1\ti5\ts\tModMedic\n";
        check(apply_overlay("s2u_vendor.tsv", vendBase, vendPatch, out), "overlay append_indexed s2u_vendor applies");
        std::vector<TsvRow> vrows;
        std::string verr;
        check(tsv_d1_text(out, vrows, &verr) && out.find("sn\t\t\ti\t2\n") != std::string::npos &&
                  out.find("srows\ti2\ti5\ts\tModMedic\n") != std::string::npos,
              "overlay append_indexed s2u_vendor increments srows iN and updates sn");
    }

    // 7. Embedded s2u_b164.tsv sanity check (361 add, 2424 rem)
    {
        std::string b164;
        check(data("s2u_b164.tsv", b164) && !b164.empty(), "s2u_b164.tsv embedded in RCDATA");
        int nAdd = 0, nRem = 0;
        bool hasSampleAdd = false, hasSampleRem = false;
        for (const auto &ln : split(b164, '\n', false))
        {
            auto c = split(ln, '\t', true);
            if (c.size() == 2 && c[0] == "add")
            {
                ++nAdd;
                if (c[1] == "ANCQ01_ItemAdd_VadaHvorostPDA")
                    hasSampleAdd = true;
            }
            else if (c.size() == 3 && c[0] == "rem")
            {
                ++nRem;
                if (c[1] == "A-life_interrupts_Despawn_BP_NPCPlaceholder71" &&
                    c[2] == "E6AA83D248BEE9357568C28CA59C9095")
                    hasSampleRem = true;
            }
        }
        check(nAdd == 429 && nRem == 2430 && hasSampleAdd && hasSampleRem,
              "s2u_b164.tsv exact counts add=" + std::to_string(nAdd) + " rem=" + std::to_string(nRem));
    }

    // 8. End-to-end 4-layer integration test through x0::data() and x0::table()
    {
        std::wstring root = dir + L"ov_e2e";
        rm_tree_test(root);
        std::wstring modsPak = root + L"\\~mods";
        std::wstring modDir = root + L"\\mod";
        CreateDirectoryW(root.c_str(), nullptr);
        CreateDirectoryW(modsPak.c_str(), nullptr);
        CreateDirectoryW((modsPak + L"\\b").c_str(), nullptr);
        CreateDirectoryW(modDir.c_str(), nullptr);
        CreateDirectoryW((modDir + L"\\pack_data").c_str(), nullptr);
        CreateDirectoryW((modDir + L"\\mod_data").c_str(), nullptr);

        write_bin(modsPak + L"\\a.pak", aBytes, false);
        write_bin(modsPak + L"\\b\\c.pak", bcBytes, false);
        write_bin(modsPak + L"\\zzzzzz_Nola_P.pak", std::string(99, 'z'), false);
        write_bin(modsPak + L"\\zzzzzzz_NolaNpcCopy_P.pak", std::string(59, 'q'), false);

        std::wstring packSigDir = modDir + L"\\pack_data\\" + u2w(expect_vec);
        std::wstring modA = modDir + L"\\mod_data\\01_alpha";
        std::wstring modB = modDir + L"\\mod_data\\02_beta";
        CreateDirectoryW(packSigDir.c_str(), nullptr);
        CreateDirectoryW(modA.c_str(), nullptr);
        CreateDirectoryW(modB.c_str(), nullptr);

        // Layer 2 (pack_data) replaces base s2u_kit.tsv and attempts to override denied flags.tsv
        write_bin(packSigDir + L"\\s2u_kit.tsv", "PackItem\t10\nSharedItem\t1\nDropMe\t3\n", false);
        write_bin(packSigDir + L"\\flags.tsv",
                  "key\ttype\tdefault\trole_host\trole_client\tscope\thc\nhacked\ti\t1\t\t\tuser\t0\n", false);

        // Layer 3 (mod_data) stacks 01_alpha then 02_beta alphabetically
        write_bin(modA + L"\\s2u_kit.tsv", "SharedItem\t2\nAlphaItem\t4\n-DropMe\n", false);
        write_bin(modA + L"\\flags.tsv", "#replace\nhacked_mod\n", false);
        write_bin(modB + L"\\s2u_kit.tsv", "SharedItem\t9\nBetaItem\t7\n", false);

        std::string vanillaFlags;
        check(data("flags.tsv", vanillaFlags) && !vanillaFlags.empty(), "e2e capture vanilla flags.tsv");

        g_log.clear();
        set_overlay_dirs_for_test(modDir, modsPak);

        // Denied table stays vanilla even with pack_data & mod_data present
        std::string gotFlags;
        check(data("flags.tsv", gotFlags) && gotFlags == vanillaFlags,
              "e2e deny-list blocks pack_data and mod_data for flags.tsv");

        // Non-denied table resolves Layer 4 -> Layer 2 -> Layer 3 (01_alpha -> 02_beta)
        std::string gotKit, gotKitTab;
        check(data("s2u_kit.tsv", gotKit) && gotKit == "PackItem\t10\nSharedItem\t9\nAlphaItem\t4\nBetaItem\t7\n",
              "e2e 4-layer stack resolves pack_data -> 01_alpha -> 02_beta via x0::data()");
        check(table("s2u_kit.tsv", gotKitTab) && gotKitTab == gotKit, "e2e 4-layer stack identical via x0::table()");
        check(overlay_pak_sig() == expect_vec, "e2e computed pak_sig matches test vector");
        check(has_log("io.overlay pak_sig=" + expect_vec + " pack_hit=1 pak_nola=0 mods=2"),
              "e2e logs io.overlay once in logfmt");
        // NOLA self pak present but unreadable -> schema 0; legacy 7-z shadow pak is reported.
        check(nola_pak_schema() == 0 && has_log("pak.meta ok=0 why=missing_or_unreadable"),
              "e2e unreadable NOLA pak reports pak.meta ok=0");
        check(has_log("pak.shadow_legacy file=zzzzzzz_NolaNpcCopy_P.pak action=delete") &&
                  has_log("io.nola_pak ok=0 why=legacy_npccopy_shadow file=zzzzzzz_NolaNpcCopy_P.pak"),
              "e2e legacy 7-z shadow pak is reported at startup");
        check(nola_pak_status().rfind("ok=0 why=legacy_npccopy_shadow", 0) == 0,
              "nola status pak line reports the legacy shadow: " + nola_pak_status());

        // Layer 1 (dev bridge) still wins over pack_data + mod_data
        write_text(dir + L"s2u_kit.tsv", "DevWin\t99\n", false);
        std::string gotDev;
        check(table("s2u_kit.tsv", gotDev) && gotDev == "DevWin\t99\n", "e2e Layer 1 bridge wins over Layer 2/3");
        remove_file(dir + L"s2u_kit.tsv");

        reset_overlay_for_test();
        rm_tree_test(root);
    }

    // 8b. Mod paks present but pack_data holds no folder for their sig: the overlay is stale and says so once.
    {
        std::wstring root = dir + L"ov_stale";
        rm_tree_test(root);
        std::wstring modsPak = root + L"\\~mods";
        std::wstring modDir = root + L"\\mod";
        CreateDirectoryW(root.c_str(), nullptr);
        CreateDirectoryW(modsPak.c_str(), nullptr);
        CreateDirectoryW(modDir.c_str(), nullptr);
        CreateDirectoryW((modDir + L"\\pack_data").c_str(), nullptr);

        // No mod paks (the NOLA self pak does not count): vanilla, nothing to warn about.
        write_bin(modsPak + L"\\zzzzzz_Nola_P.pak", std::string(40, 'z'), false);
        g_log.clear();
        set_overlay_dirs_for_test(modDir, modsPak);
        check(!overlay_stale() && !has_log("io.overlay_stale"), "stale: vanilla ~mods does not warn");
        reset_overlay_for_test();

        write_bin(modsPak + L"\\a.pak", std::string(64, 'a'), false);
        set_overlay_dirs_for_test(modDir, modsPak);
        const std::string sig = overlay_pak_sig();
        reset_overlay_for_test();

        // Mods present, pack_data empty: warn.
        g_log.clear();
        set_overlay_dirs_for_test(modDir, modsPak);
        check(overlay_stale() && has_log("io.overlay_stale pak_sig=" + sig + " have=0"),
              "stale: mods without pack_data warn once");
        reset_overlay_for_test();

        // pack_data only holds a folder for an older mod set: still stale, and the other folder is counted.
        CreateDirectoryW((modDir + L"\\pack_data\\0123456789abcdef").c_str(), nullptr);
        g_log.clear();
        set_overlay_dirs_for_test(modDir, modsPak);
        check(overlay_stale() && has_log("io.overlay_stale pak_sig=" + sig + " have=1"),
              "stale: pack_data for another sig warns");
        reset_overlay_for_test();

        // pack_data has the folder for the current mod set: no warning.
        CreateDirectoryW((modDir + L"\\pack_data\\" + u2w(sig)).c_str(), nullptr);
        g_log.clear();
        set_overlay_dirs_for_test(modDir, modsPak);
        check(!overlay_stale() && has_log("io.overlay pak_sig=" + sig + " pack_hit=1") && !has_log("io.overlay_stale"),
              "stale: matching pack_data does not warn");
        reset_overlay_for_test();
        rm_tree_test(root);
    }

    // 1d. Real V3 + Zlib self-pak read (needs the repak CLI; skipped when it is not installed).
    {
        const std::wstring repak = L"..\\..\\.tools\\repak\\bin\\repak.exe";
        if (file_exists(repak))
        {
            std::wstring base = tmpdir();
            CreateDirectoryW(base.c_str(), nullptr); // the e2e block above may have removed it
            std::wstring root = base + L"zl";
            std::wstring mods = root + L"\\mods";
            std::wstring modDir = root + L"\\mod";
            std::wstring stage = mods + L"\\zzzzzz_Nola_P";
            CreateDirectoryW(root.c_str(), nullptr);
            CreateDirectoryW(mods.c_str(), nullptr);
            CreateDirectoryW(modDir.c_str(), nullptr);
            CreateDirectoryW(stage.c_str(), nullptr);
            CreateDirectoryW((stage + L"\\Stalker2").c_str(), nullptr);
            CreateDirectoryW((stage + L"\\Stalker2\\Content").c_str(), nullptr);
            CreateDirectoryW((stage + L"\\Stalker2\\Content\\NOLA").c_str(), nullptr);
            const std::string metaText = "pak_schema=2\ns2p_folded=1\nloot_body_proto=1\nnode_count=42\n"
                                         "file_count=2\nstatic_sha16=deadbeefdeadbeef\n";
            const bool packed = write_bin(stage + L"\\Stalker2\\Content\\NOLA\\pak_meta.txt", metaText, false) &&
                                run_pack_cmd(L"\"" + repak +
                                             L"\" pack -q --version V3 --compression Zlib "
                                             L"--mount-point ../../../ \"" +
                                             stage + L"\"");
            check(packed, "V3+Zlib fixture pak built with repak");
            if (packed)
            {
                g_log.clear();
                set_overlay_dirs_for_test(modDir, mods);
                check(nola_pak_schema() == 2, "V3+Zlib self pak pak_meta read -> schema 2");
                check(has_log("pak.meta schema=2 s2p_folded=1 loot_body_proto=1 nodes=42 files=2 "
                              "static_sha16=deadbeefdeadbeef"),
                      "V3+Zlib self pak logs the parsed pak_meta");
                check(has_log("io.nola_pak ok=1 schema=2"), "V3+Zlib self pak reports io.nola_pak ok=1");
                check(overlay_pak_sig() == "vanilla", "self pak stays excluded from pak_sig");
                check(nola_pak_status() == "ok=1 schema=2", "nola status pak line ok: " + nola_pak_status());
                reset_overlay_for_test();
            }
            rm_tree_test(root);
        }
    }
}

static void t_modsub()
{
    using namespace x0::modsub;
    // 1. Base64url round-trip (empty, 1..4 bytes, full 0..255 byte range, no padding)
    {
        std::vector<uint8_t> dec;
        check(b64url_encode(nullptr, 0).empty() && b64url_decode("", dec) && dec.empty(), "modsub b64 empty");
        std::vector<uint8_t> all256(256);
        for (int i = 0; i < 256; ++i)
            all256[(size_t)i] = static_cast<uint8_t>(i);
        for (size_t n : {size_t(1), size_t(2), size_t(3), size_t(4), size_t(5), size_t(256)})
        {
            std::string enc = b64url_encode(all256.data(), n);
            bool charsOk = enc.find('=') == std::string::npos && enc.find('+') == std::string::npos &&
                           enc.find('/') == std::string::npos;
            bool decOk =
                b64url_decode(enc, dec) && dec.size() == n && std::equal(dec.begin(), dec.end(), all256.begin());
            check(charsOk && decOk, "modsub b64 round-trip n=" + std::to_string(n));
        }
        check(!b64url_decode("A", dec), "modsub b64 rejects len%4==1");
        check(!b64url_decode("AB==", dec), "modsub b64 rejects '=' padding");
        check(!b64url_decode("AB+C", dec), "modsub b64 rejects '+'");
        check(!b64url_decode("AB/C", dec), "modsub b64 rejects '/'");
        check(!b64url_decode("AB", dec), "modsub b64 rejects non-zero trailing pad bits");
    }

    // 2. Deny list matching (comma-separated, trims empty/spaces, case-insensitive, rejects / and ;)
    {
        auto toks =
            parse_deny_list(", PIR_ModWorldSubSystem_StashRework_C , , FooSub_C , bad/slash , bad;semi , has space ");
        check(toks.size() == 2 && toks[0] == "pir_modworldsubsystem_stashrework_c" && toks[1] == "foosub_c",
              "modsub deny list parse");
        const std::string pirPath =
            "/PIR/Blueprints/PIR_ModWorldSubSystem_StashRework.PIR_ModWorldSubSystem_StashRework_C";
        const std::string bpPath =
            "/PointOfNoReturn-BackpacksPack/GameLite/Blueprints/BP_BackpacksPackInit.BP_BackpacksPackInit_C";
        check(is_denied(pirPath, toks), "modsub deny matches PIR stash rework");
        check(is_denied("/Mod/Sub/FOOSUB_C", toks), "modsub deny case-insensitive match");
        check(!is_denied(bpPath, toks), "modsub deny does not match BackpacksPackInit");
        check(!is_denied(bpPath, parse_deny_list("")), "modsub empty deny list matches nothing");
    }

    // 3. Vault V1 ;M| encode / decode & caps (8 KB entry, 24 KB aggregate, 100 KB vault cap, 32 max entries)
    {
        const std::string bpPath =
            "/PointOfNoReturn-BackpacksPack/GameLite/Blueprints/BP_BackpacksPackInit.BP_BackpacksPackInit_C";
        std::vector<uint8_t> raw = {0x01, 0x02, 0x03, 0xFA, 0xFB, 0xFC, 0x00, 0xFF};
        Entry good{bpPath, "bin", b64url_encode(raw.data(), raw.size())};
        Entry badPath{"/Bad;Path|Here", "bin", good.b64_data};
        Entry badFmt{bpPath, "json", good.b64_data};
        Entry badB64{bpPath, "bin", "not+valid/b64="};

        std::string payload = "V1|12345|98;W|1|Ak74;I|2|Medkit";
        auto ar = append_mod_entries(payload, {good, badPath, badFmt, badB64});
        check(ar.appended == 1 && ar.dropped_invalid == 3 && ar.dropped_cap == 0,
              "modsub append keeps valid and drops invalid");

        std::vector<Entry> parsed;
        check(parse_v1_mod_entries(payload, parsed) && parsed.size() == 1 && parsed[0].class_path == bpPath &&
                  parsed[0].fmt == "bin" && parsed[0].b64_data == good.b64_data,
              "modsub V1 parse extracts M| records cleanly alongside W| and I|");
        std::vector<uint8_t> dec;
        check(b64url_decode(parsed[0].b64_data, dec) && dec == raw, "modsub V1 decoded bytes match original");

        // 8 KB single-entry cap: oversized entry dropped, subsequent small entry still kept
        std::string hugeB64(kMaxEntryBytes, 'A');
        Entry huge{"/Mod/Huge.Huge_C", "bin", hugeB64};
        std::string pCap = "V1|0|100";
        std::vector<std::string> dropped;
        auto arHuge = append_mod_entries(pCap, {huge, good}, &dropped);
        check(arHuge.appended == 1 && arHuge.dropped_cap == 1 && dropped.size() == 1 &&
                  dropped[0] == "/Mod/Huge.Huge_C",
              "modsub 8KB entry cap drops huge entry without starving small entry");

        // 24 KB aggregate cap: 4 x 7000 B entries -> 3 kept (21 KB), 4th dropped
        std::vector<Entry> batch;
        std::string chunk6900(6900, 'A');
        for (int i = 0; i < 4; ++i)
            batch.push_back({"/Mod/S" + std::to_string(i) + ".S_C", "bin", chunk6900});
        std::string p24 = "V1|0|100";
        auto ar24 = append_mod_entries(p24, batch);
        check(ar24.appended == 3 && ar24.dropped_cap == 1 && ar24.mod_bytes <= kMaxTotalModBytes,
              "modsub 24KB aggregate cap enforced");

        // 100 KB total vault cap (100000 - basePayloadSize)
        std::string p100(95000, 'X');
        std::string chunk3000(3000, 'A');
        std::vector<Entry> two3k = {{"/Mod/A.A_C", "bin", chunk3000}, {"/Mod/B.B_C", "bin", chunk3000}};
        auto ar100 = append_mod_entries(p100, two3k);
        check(ar100.appended == 1 && ar100.dropped_cap == 1 && p100.size() <= kVaultMaxBytes,
              "modsub 100KB total vault cap enforced");

        // 32 max entries cap
        std::vector<Entry> many;
        for (int i = 0; i < 35; ++i)
            many.push_back({"/Mod/E" + std::to_string(i) + ".E_C", "bin", "AAAA"});
        std::string p32 = "V1|0|100";
        auto ar32 = append_mod_entries(p32, many);
        check(ar32.appended == kMaxEntries && ar32.dropped_cap == 3, "modsub 32 max entries cap enforced");
    }

    // 4. Vault client_finish_restore(ok) data-loss invariant
    check(should_schedule_archive(true) && !should_schedule_archive(false),
          "modsub vault restore archive only scheduled when apply succeeds");

    // 5. Restore verification: per-class size+hash against a later capture, one retry, then the warning
    {
        using Act = RestoreVerify::Act;
        auto ent = [](const char *cls, std::vector<uint8_t> raw) {
            return Entry{cls, "bin", b64url_encode(raw.data(), raw.size())};
        };
        const Entry packRec = ent("/Mod/Pack.Pack_C", std::vector<uint8_t>(299, 0x11));
        const Entry packDef = ent("/Mod/Pack.Pack_C", std::vector<uint8_t>(294, 0x22));
        const Entry mcm = ent("/Mod/Mcm.Mcm_C", std::vector<uint8_t>(304, 0x33));
        const std::vector<Entry> record = {packRec, mcm};

        {
            RestoreVerify v;
            v.begin(record, 100.0);
            check(v.active() && !v.sample_due(100.5) && v.sample_due(101.0),
                  "modsub verify: first sample waits for the Blueprint to settle");
            check(v.step(101.0, {packRec, mcm}, true) == Act::verified && !v.active() && v.lines().size() == 2 &&
                      v.lines()[0].ok && v.lines()[1].ok,
                  "modsub verify: matching size+hash per class verifies and releases the gate");
        }
        {
            RestoreVerify v;
            v.begin(record, 100.0);
            // The Blueprint answers with nothing first, then with its default state (the logged BackpacksPack case).
            check(v.step(101.0, {mcm}, true) == Act::none, "modsub verify: an empty class is pending, not a verdict");
            check(v.step(102.5, {packDef, mcm}, true) == Act::none && v.active(),
                  "modsub verify: a differing class is not final inside the settle window");
            int retries = 0, warns = 0, verified = 0;
            Act a = v.step(104.0, {packDef, mcm}, true);
            retries += a == Act::retry;
            check(retries == 1 && v.lines().size() == 2 && !v.lines()[0].ok && v.lines()[0].want.bytes == 299 &&
                      v.lines()[0].got.bytes == 294 && v.lines()[1].ok,
                  "modsub verify: a final mismatch retries the load");
            const auto again = v.retry_entries();
            check(again.size() == 1 && again[0].class_path == packRec.class_path &&
                      again[0].b64_data == packRec.b64_data,
                  "modsub verify: only the class that differs is loaded again");
            for (double t = 105.0; t < 120.0; t += 0.25)
            {
                if (!v.sample_due(t))
                    continue;
                a = v.step(t, {packDef, mcm}, true);
                retries += a == Act::retry;
                warns += a == Act::warn;
                verified += a == Act::verified;
            }
            check(retries == 1 && warns == 1 && verified == 0 && !v.active(),
                  "modsub verify: exactly one retry, then exactly one warning");
        }
        {
            RestoreVerify v;
            v.begin(record, 100.0);
            check(v.step(104.0, {packDef, mcm}, true) == Act::retry, "modsub verify: retry armed");
            check(v.step(105.2, {packRec, mcm}, true) == Act::verified && !v.active(),
                  "modsub verify: a retry that took verifies without a warning");
        }
        {
            RestoreVerify v;
            v.begin(record, 100.0);
            check(v.step(104.0, {packDef, mcm}, false) == Act::none && v.active(),
                  "modsub verify: no retry while the pawn or world is not ready");
            check(v.step(105.0, {packDef, mcm}, true) == Act::retry,
                  "modsub verify: the retry runs once the pawn and world are ready");
        }
        {
            RestoreVerify v;
            v.begin(record, 100.0);
            check(v.step(100.0 + RestoreVerify::kGateMaxS, {}, false) == Act::giveup && !v.active(),
                  "modsub verify: the gate cannot stay closed forever");
        }
        {
            RestoreVerify v;
            v.begin({Entry{"/Mod/Bad.Bad_C", "bin", "A"}}, 100.0);
            check(!v.active(), "modsub verify: an undecodable record arms nothing");
        }
        {
            // A default-state capture taken right after the restore must not replace the record.
            RestoreVerify v;
            v.begin(record, 100.0);
            const Entry other = ent("/Mod/Other.Other_C", std::vector<uint8_t>(10, 0x44));
            std::vector<Entry> cap = {packDef, other};
            v.overlay(cap);
            auto find = [&](const char *cls) -> const Entry * {
                for (const auto &e : cap)
                    if (e.class_path == cls)
                        return &e;
                return nullptr;
            };
            check(find("/Mod/Pack.Pack_C") && find("/Mod/Pack.Pack_C")->b64_data == packRec.b64_data &&
                      find("/Mod/Mcm.Mcm_C") && find("/Mod/Other.Other_C"),
                  "modsub verify: until verified the record stands in for the live capture, other classes pass");
            (void)v.step(101.0, {packRec, mcm}, true);
            cap = {packDef};
            v.overlay(cap);
            check(cap.size() == 1 && cap[0].b64_data == packDef.b64_data,
                  "modsub verify: after the verdict captures pass through unchanged");
        }
    }
}

static void t_parse()
{
    int64_t i64 = 77;
    check(nola::parse_i64("0", i64) && i64 == 0, "parse_i64 zero");
    check(nola::parse_i64("42", i64) && i64 == 42, "parse_i64 positive");
    check(nola::parse_i64("-1234567890123", i64) && i64 == -1234567890123LL, "parse_i64 negative");
    check(nola::parse_i64("9223372036854775807", i64) && i64 == INT64_MAX, "parse_i64 INT64_MAX");
    check(nola::parse_i64("-9223372036854775808", i64) && i64 == INT64_MIN, "parse_i64 INT64_MIN");
    i64 = 99;
    check(!nola::parse_i64("", i64) && i64 == 99, "parse_i64 empty");
    check(!nola::parse_i64("12abc", i64) && i64 == 99, "parse_i64 trailing garbage preserves out");
    check(!nola::parse_i64(" 12", i64) && i64 == 99, "parse_i64 leading space");
    check(!nola::parse_i64("+12", i64) && i64 == 99, "parse_i64 leading plus");
    check(!nola::parse_i64("12 ", i64) && i64 == 99, "parse_i64 trailing space");
    check(!nola::parse_i64("9223372036854775808", i64) && i64 == 99, "parse_i64 overflow positive");
    check(!nola::parse_i64("-9223372036854775809", i64) && i64 == 99, "parse_i64 overflow negative");
    check(!nola::parse_i64("abc", i64) && i64 == 99, "parse_i64 non-numeric");
    check(!nola::parse_i64("-", i64) && i64 == 99, "parse_i64 bare minus");

    int32_t i32 = 77;
    check(nola::parse_i32("0", i32) && i32 == 0, "parse_i32 zero");
    check(nola::parse_i32("-42", i32) && i32 == -42, "parse_i32 negative");
    check(nola::parse_i32("2147483647", i32) && i32 == INT32_MAX, "parse_i32 INT32_MAX");
    check(nola::parse_i32("-2147483648", i32) && i32 == INT32_MIN, "parse_i32 INT32_MIN");
    i32 = 55;
    check(!nola::parse_i32("", i32) && i32 == 55, "parse_i32 empty");
    check(!nola::parse_i32("12abc", i32) && i32 == 55, "parse_i32 trailing garbage preserves out");
    check(!nola::parse_i32(" 12", i32) && i32 == 55, "parse_i32 leading space");
    check(!nola::parse_i32("2147483648", i32) && i32 == 55, "parse_i32 overflow positive");
    check(!nola::parse_i32("-2147483649", i32) && i32 == 55, "parse_i32 overflow negative");
    check(!nola::parse_i32("xyz", i32) && i32 == 55, "parse_i32 non-numeric");

    double f64 = 7.5;
    check(nola::parse_f64("0", f64) && f64 == 0.0, "parse_f64 zero");
    check(nola::parse_f64("12.5", f64) && f64 == 12.5, "parse_f64 decimal");
    check(nola::parse_f64("-3.25", f64) && f64 == -3.25, "parse_f64 negative");
    check(nola::parse_f64("1.5e-2", f64) && f64 == 0.015, "parse_f64 scientific");
    f64 = 3.5;
    check(!nola::parse_f64("", f64) && f64 == 3.5, "parse_f64 empty");
    check(!nola::parse_f64("12.5abc", f64) && f64 == 3.5, "parse_f64 trailing garbage preserves out");
    check(!nola::parse_f64(" 1.5", f64) && f64 == 3.5, "parse_f64 leading space");
    check(!nola::parse_f64("+1.5", f64) && f64 == 3.5, "parse_f64 leading plus");
    check(!nola::parse_f64("1e999", f64) && f64 == 3.5, "parse_f64 overflow");
    check(!nola::parse_f64("notanumber", f64) && f64 == 3.5, "parse_f64 non-numeric");
}

// The bridge reads '#TAG:payload' strings with one rule: a frame ends at the next '#' of any kind, so a payload never
// contains '#'. These pins fix that rule for each reader on the same awkward inputs.
static std::string tags_str(std::string_view x1)
{
    std::string o;
    for (auto &t : x1_tags(x1))
        o += std::string(t.tag) + "=" + std::string(t.pay) + "@" + std::to_string(t.begin) + "-" +
             std::to_string(t.end) + ";";
    return o;
}
static std::string first_str(std::string_view x1, std::string_view tag)
{
    std::string o;
    return x1_first(x1, tag, o) ? "[" + o + "]" : "none";
}
static std::string strip_str(std::string_view x1, std::set<std::string> tags, bool lead)
{
    return x1_strip(x1, tags, lead);
}
static std::string rpart_str(const std::string &x1, const char *tag)
{
    Bridge &B = bridge();
    coop_session_reset();
    bool ch = false;
    const std::string js = "{\"v\":2,\"sid\":\"fr1\",\"t\":%T%,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"" + x1 + "\"}";
    for (const char *t : {"1.0", "2.0"})
    {
        std::string j = js;
        j.replace(j.find("%T%"), 3, t);
        B.take_in(j, 100.0, ch);
    }
    std::string v;
    const bool ok = rpart(tag, v);
    coop_session_reset();
    return ok ? "[" + v + "]" : "none";
}
static std::string pure_frames(std::string_view s, nola::x1::End end)
{
    std::string o;
    for (const nola::x1::Frame &f : nola::x1::frames(s, end))
        o += std::string(f.tag) + "=" + std::string(f.payload) + "@" + std::to_string(f.begin) + "-" +
             std::to_string(f.end) + ";";
    return o;
}
static void t_x1_parser()
{
    using nola::x1::End;
    const End any = End::any_hash, nxt = End::next_header;
    struct Row
    {
        const char *in;
        const char *any;
        const char *nxt;
    };
    const Row rows[] = {
        {"#AB:x#y", "AB=x@0-5;", "AB=x#y@0-7;"},
        {"#AB:#", "AB=@0-4;", "AB=#@0-5;"},
        {"#AB:x#CD:z", "AB=x@0-5;CD=z@5-10;", "AB=x@0-5;CD=z@5-10;"},
        {"#AB:", "AB=@0-4;", "AB=@0-4;"},
        {"#AB x", "", ""},
        {"#AB:1#CD:2", "AB=1@0-5;CD=2@5-10;", "AB=1@0-5;CD=2@5-10;"},
        {"lead#AB:x", "AB=x@4-9;", "AB=x@4-9;"},
        {"#aB:x", "", ""},
        {"#:x", "", ""},
        {"#1B:x", "", ""},
        {"#AB:x#y#CD:z", "AB=x@0-5;CD=z@7-12;", "AB=x#y@0-7;CD=z@7-12;"},
        {"#AB:x#", "AB=x@0-5;", "AB=x#@0-6;"},
        {"#A#B:q", "B=q@2-6;", "B=q@2-6;"},
        {"#AB:x#CD:", "AB=x@0-5;CD=@5-9;", "AB=x@0-5;CD=@5-9;"},
        {"#AB:x#aB:y#CD:z", "AB=x@0-5;CD=z@10-15;", "AB=x#aB:y@0-10;CD=z@10-15;"},
        {"", "", ""},
        {"#", "", ""},
        {"#A:", "A=@0-3;", "A=@0-3;"},
        {"#A", "", ""},
    };
    for (const Row &r : rows)
    {
        check(pure_frames(r.in, any) == r.any, ("x1 frames any_hash: " + std::string(r.in)).c_str());
        check(pure_frames(r.in, nxt) == r.nxt, ("x1 frames next_header: " + std::string(r.in)).c_str());
    }
    check(nola::x1::lead("lead#AB:x", any) == "lead" && nola::x1::lead("a#b#CD:x", any) == "a" &&
              nola::x1::lead("a#b#CD:x", nxt) == "a#b" && nola::x1::lead("plain", nxt) == "plain" &&
              nola::x1::lead("#AB:x", nxt).empty(),
          "x1 lead: ends at the first '#' or the first header");

    size_t colon = 0;
    check(nola::x1::find_header("a#b#CD:x", 0, colon) == 3 && colon == 6 &&
              nola::x1::find_header("#A:", 0, colon) == 0 &&
              nola::x1::find_header("#A", 0, colon) == std::string_view::npos &&
              nola::x1::find_header("#:x", 0, colon) == std::string_view::npos &&
              nola::x1::find_header("#aB:x", 0, colon) == std::string_view::npos &&
              nola::x1::find_header("#AB:x#CD:y", 1, colon) == 5 &&
              nola::x1::find_header("#AB:x", 1, colon) == std::string_view::npos,
          "x1 header: [A-Z][A-Z0-9]* then ':' and the start offset");

    nola::x1::Frame f;
    check(nola::x1::find_frame("#AB:1#AB:2", "AB", any, f) && f.payload == "1" && f.begin == 0 && f.end == 5 &&
              nola::x1::find_frame("#AB:1#AB:2", "AB", any, f, 1) && f.payload == "2" && f.begin == 5,
          "x1 find: first match at or after the offset");
    check(nola::x1::find_frame("#AB:x#y", "AB", nxt, f) && f.payload == "x#y" &&
              nola::x1::find_frame("#AB:x#y", "AB", any, f) && f.payload == "x",
          "x1 find: payload end follows the rule given");
    check(!nola::x1::find_frame("#AB:x", "A", any, f) && !nola::x1::find_frame("#AB x", "AB", any, f) &&
              !nola::x1::find_frame("", "AB", any, f) && !nola::x1::find_frame("#AB:", "ABC", any, f),
          "x1 find: exact tag and ':' required");
    check(nola::x1::find_frame("#low:v#AB:1", "low", any, f) && f.payload == "v",
          "x1 find: a tag outside the header charset matches literally");
    check(nola::x1::payload_of("#AB:x#CD:z", "CD", any) == "z" && nola::x1::payload_of("#AB:x", "CD", any).empty() &&
              nola::x1::payload_of("#AB:", "AB", any).empty(),
          "x1 payload_of: empty when absent or empty");

    // Over every short string on a small alphabet: frames never overlap, stay in order, and a '#' in an any_hash
    // payload is impossible; next_header frames tile the text after the lead exactly.
    const char alpha[] = {'#', 'A', '1', ':', 'x', 'a'};
    bool tiled = true, ordered = true, no_hash = true, lead_ok = true;
    std::string s;
    std::function<void(int)> rec = [&](int left) {
        for (End end : {any, nxt})
        {
            size_t prev = 0;
            std::string rebuilt(nola::x1::lead(s, end));
            for (const nola::x1::Frame &fr : nola::x1::frames(s, end))
            {
                if (fr.begin < prev || fr.end < fr.begin + 3 || fr.end > s.size())
                    ordered = false;
                prev = fr.end;
                if (end == any && fr.payload.find('#') != std::string_view::npos)
                    no_hash = false;
                if (end == nxt)
                    rebuilt += s.substr(fr.begin, fr.end - fr.begin);
            }
            if (end == nxt && rebuilt != s)
                tiled = false;
            if (end == any && nola::x1::lead(s, any).find('#') != std::string_view::npos)
                lead_ok = false;
        }
        if (!left)
            return;
        for (char c : alpha)
        {
            s.push_back(c);
            rec(left - 1);
            s.pop_back();
        }
    };
    rec(7);
    check(tiled && ordered && no_hash && lead_ok,
          "x1 frames: tiling, order and payload rules hold on all short strings");
}

static void t_x1_frame_rules()
{
    check(tags_str("#AB:x#y") == "AB=x@0-5;", "x1 tags: '#' inside a payload ends the frame");
    check(tags_str("#AB:#") == "AB=@0-4;", "x1 tags: lone '#' payload is empty");
    check(tags_str("#AB:x#CD:z") == "AB=x@0-5;CD=z@5-10;", "x1 tags: two frames");
    check(tags_str("#AB:") == "AB=@0-4;", "x1 tags: empty payload");
    check(tags_str("#AB x").empty(), "x1 tags: missing ':' is not a frame");
    check(tags_str("#AB:1#CD:2") == "AB=1@0-5;CD=2@5-10;", "x1 tags: back-to-back frames");
    check(tags_str("lead#AB:x") == "AB=x@4-9;", "x1 tags: leading text is skipped");
    check(tags_str("#aB:x").empty() && tags_str("#:x").empty() && tags_str("#1B:x").empty(),
          "x1 tags: tag must be [A-Z][A-Z0-9]*");
    check(tags_str("#AB:x#y#CD:z") == "AB=x@0-5;CD=z@7-12;", "x1 tags: text after a stray '#' is dropped");
    check(tags_str("#AB:x#") == "AB=x@0-5;", "x1 tags: trailing '#' is dropped");
    check(tags_str("#A#B:q") == "B=q@2-6;", "x1 tags: header after a tagless '#'");
    check(tags_str("#AB:x#CD:") == "AB=x@0-5;CD=@5-9;", "x1 tags: empty last payload");

    check(first_str("#AB:x#y", "AB") == "[x]" && first_str("#AB:#", "AB") == "[]", "x1 first: payload cut at '#'");
    check(first_str("#AB:x#CD:z", "CD") == "[z]" && first_str("#AB:x#y#CD:z", "CD") == "[z]",
          "x1 first: finds a later frame");
    check(first_str("#AB x", "AB") == "none" && first_str("#AB:x", "A") == "none" && first_str("", "AB") == "none",
          "x1 first: needs the exact tag and ':'");
    check(first_str("#AB:1#AB:2", "AB") == "[1]", "x1 first: first duplicate wins");
    check(first_str("#low:v#AB:1", "low") == "[v]" && first_str("#aB:x", "aB") == "[x]",
          "x1 first: a tag outside [A-Z][A-Z0-9]* still matches literally");
    check(first_str("#AB:", "AB") == "[]", "x1 first: empty payload is found");

    check(x1_lead("lead#AB:x") == "lead" && x1_lead("a#b#AB:x") == "a" && x1_lead("#AB:x").empty() &&
              x1_lead("plain") == "plain" && x1_lead("").empty(),
          "x1 lead: text before the first '#'");

    check(strip_str("#AB:x#y#CD:z", {"AB"}, false) == "#y#CD:z", "x1 strip: text after a stray '#' stays");
    check(strip_str("#AB:x#y#CD:z", {"CD"}, false) == "#AB:x#y", "x1 strip: a later frame is removed");
    check(strip_str("lead#AB:x#CD:z", {"AB"}, true) == "#CD:z" &&
              strip_str("lead#AB:x#CD:z", {"AB"}, false) == "lead#CD:z",
          "x1 strip: lead removed only on request");
    check(strip_str("a#b#AB:x", {"CD"}, true) == "#b#AB:x", "x1 strip: lead ends at the first '#'");
    check(strip_str("#AB:1#AB:2#CD:3", {"AB"}, false) == "#CD:3", "x1 strip: every duplicate is removed");

    check(rpart_str("W0#H:host,v1,b1,Medium,nx1#AB1:he#llo#CD1:z", "AB1") == "[he]" &&
              rpart_str("W0#H:host,v1,b1,Medium,nx1#AB1:he#llo#CD1:z", "CD1") == "[z]",
          "x1 index: '#' inside a payload ends the frame");
    check(rpart_str("W0#H:host,v1,b1,Medium,nx1#AB1:#CD1:z", "AB1") == "[]" &&
              rpart_str("W0#H:host,v1,b1,Medium,nx1#AB1:#CD1:z", "CD1") == "[z]",
          "x1 index: empty payload then a frame");
    check(rpart_str("W0#H:host,v1,b1,Medium,nx1#AB1 x#CD1:z", "AB1") == "none", "x1 index: missing ':' is not a frame");
    check(rpart_str("W0#H:host,v1,b1,Medium,nx1#ab1:q#CD1:z", "ab1") == "[q]",
          "x1 index: non-standard tag falls back to the literal lookup");
}

static void t_slow_x1_tags()
{
    fset("netrel", Val::I(0), "test");
    double clk = 10.0;
    sched().clock = [&] { return clk; };

    Bridge H;
    H.sid = "500-1";
    H.nonce = "aa1122";
    H.vw[0].peer.p.state = Peer::up;
    H.vw[0].peer.p.live = true;
    H.vw[0].peer.p.id = "cli/1";
    H.vw[0].peer.p.sessions = 1;

    int cH = 0, cEV = 0, cQB = 0, cQI = 0, cMH = 0, cIDS = 0, cHC = 0, cCR = 0, cB = 0, cHM = 0;
    int cSS = 0, cHLD = 0, cCL = 0, cAL = 0, cAR = 0, cFH = 0, cQD = 0, cQF = 0, cQH = 0, cSB = 0;
    std::string vEV = "1,0;1:evA", vQB = "1;1:deadbeef:0:1:0;", vQI = "v,1,KeyA=1", vMH = "mod1=aaa",
                vIDS = "V;ep1;1|E;1.1;0;1;Med;1;0;0;0;m", vB = "1,5,campA", vHM = "mhash123";
    bool hcEmitNext = true;

    H.own.push_back({Mod::x0, "H",
                     [&] {
                         ++cH;
                         return std::string("#H:host,v37,c1,Medium,aa1122");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "HC",
                     [&] {
                         ++cHC;
                         if (hcEmitNext)
                         {
                             hcEmitNext = false;
                             return std::string("deadbeef;lead=1");
                         }
                         return std::string();
                     },
                     "", false});
    H.own.push_back({Mod::x0, "CR",
                     [&] {
                         ++cCR;
                         return std::string("n1,1000,2000");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "B",
                     [&] {
                         ++cB;
                         return vB;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "HM",
                     [&] {
                         ++cHM;
                         return vHM;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "EV",
                     [&] {
                         ++cEV;
                         return vEV;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "QB",
                     [&] {
                         ++cQB;
                         return vQB;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "QI",
                     [&] {
                         ++cQI;
                         return vQI;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "MH",
                     [&] {
                         ++cMH;
                         return vMH;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "IDS",
                     [&] {
                         ++cIDS;
                         return vIDS;
                     },
                     "", false});
    H.own.push_back({Mod::x0, "SS",
                     [&] {
                         ++cSS;
                         return std::string("lock1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "HLD",
                     [&] {
                         ++cHLD;
                         return std::string("1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "CL",
                     [&] {
                         ++cCL;
                         return std::string("cl1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "AL",
                     [&] {
                         ++cAL;
                         return std::string("al1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "AR",
                     [&] {
                         ++cAR;
                         return std::string("ar1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "FH",
                     [&] {
                         ++cFH;
                         return std::string("fh1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "QD",
                     [&] {
                         ++cQD;
                         return std::string("qd1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "QF",
                     [&] {
                         ++cQF;
                         return std::string("qf1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "QH",
                     [&] {
                         ++cQH;
                         return std::string("qh1");
                     },
                     "", false});
    H.own.push_back({Mod::x0, "SB",
                     [&] {
                         ++cSB;
                         return std::string("sb1");
                     },
                     "", false});

    // t = 10.00: initial run invokes all producers and emits all tags
    H.run_producers();
    std::string x0_0 = H.make_x1(clk);
    check(cH == 1 && cHC == 1 && cCR == 1 && cMH == 1 && cQB == 1 && cSS == 1 && cHLD == 1 && cQI == 1 && cB == 1 &&
              cHM == 1 && cEV == 1 && cIDS == 1 && cCL == 1 && cAL == 1 && cAR == 1 && cFH == 1 && cQD == 1 &&
              cQF == 1 && cQH == 1 && cSB == 1,
          "#18 slow tags: initial tick calls every producer once");
    std::string tmp;
    check(x1_first(x0_0, "HC", tmp) && tmp == "deadbeef;lead=1" && x1_first(x0_0, "EV", tmp) && tmp == vEV &&
              x1_first(x0_0, "QB", tmp) && tmp == vQB && x1_first(x0_0, "QI", tmp) && tmp == vQI &&
              x1_first(x0_0, "MH", tmp) && tmp == vMH && x1_first(x0_0, "IDS", tmp) && tmp == vIDS &&
              x1_first(x0_0, "B", tmp) && tmp == vB && x1_first(x0_0, "HM", tmp) && tmp == vHM,
          "#18 slow tags: initial tick emits HC/EV/QB/QI/MH/IDS/B/HM");

    // t = 10.033 and 10.066 (< 100 ms, inside 0.07 s pulse):
    // - H/HC/CR/MH/QB/SS/HLD/AR are NOT cached (called every tick); HC omits on tick 2 (no repeated 1 KB keyframe!)
    // - 10 Hz (EV/IDS/B/CL/AL/FH/HM/QD/QF/QH/SB) and 4 Hz (QI) producers stay cached
    // - EV/QB/IDS continue pulsing during 0.07 s window
    clk = 10.033;
    H.run_producers();
    std::string x0_1 = H.make_x1(clk);
    clk = 10.066;
    H.run_producers();
    std::string x0_2 = H.make_x1(clk);
    check(cH == 3 && cHC == 3 && cCR == 3 && cMH == 3 && cQB == 3 && cSS == 3 && cHLD == 3 && cQI == 1 && cB == 1 &&
              cHM == 1 && cEV == 1 && cIDS == 1 && cCL == 1 && cAL == 1 && cAR == 3 && cFH == 1 && cQD == 1 &&
              cQF == 1 && cQH == 1 && cSB == 1,
          "#18 slow tags: H/HC/CR/MH/QB/SS/HLD/AR uncached; 10 Hz and 4 Hz (QI) producers cached within 100 ms");
    check(!x1_first(x0_1, "HC", tmp) && !x1_first(x0_2, "HC", tmp),
          "#18 slow tags: self-omitting HC does NOT repeat keyframe on subsequent ticks");
    check(x1_first(x0_1, "EV", tmp) && tmp == vEV && x1_first(x0_1, "QB", tmp) && tmp == vQB &&
              x1_first(x0_1, "MH", tmp) && tmp == vMH && x1_first(x0_1, "IDS", tmp) && tmp == vIDS &&
              x1_first(x0_1, "QI", tmp) && tmp == vQI,
          "#18 slow tags: EV/QB/IDS continue emitting during 0.07 s pulse; QI and MH retained");
    check(x1_first(x0_2, "IDS", tmp) && x1_first(x0_2, "H", tmp),
          "#18 slow tags: IDS still pulsing at +66 ms and H emitted every frame");

    // t = 10.105 (>= 100 ms, < 250 ms, > 0.07 s pulse):
    // - 10 Hz tags (EV/IDS/B/CL/AL/FH/HM/QD/QF/QH/SB) refresh; 4 Hz tag (QI) STILL cached; uncached tags keep ticking!
    // - EV/QB/IDS omitted after 0.07 s pulse; MH/QI/B/HM NOT omitted
    clk = 10.105;
    H.run_producers();
    std::string x0_3 = H.make_x1(clk);
    check(cMH == 4 && cQB == 4 && cSS == 4 && cHLD == 4 && cB == 2 && cHM == 2 && cEV == 2 && cIDS == 2 && cCL == 2 &&
              cAL == 2 && cAR == 4 && cFH == 2 && cQD == 2 && cQF == 2 && cQH == 2 && cSB == 2 && cQI == 1,
          "#18 slow tags: 10 Hz tags refresh at 105 ms while QI (4 Hz) stays cached under 250 ms and MH/QB/SS/HLD/AR "
          "stay uncached");
    check(!x1_first(x0_3, "EV", tmp) && !x1_first(x0_3, "QB", tmp) && !x1_first(x0_3, "IDS", tmp) &&
              x1_first(x0_3, "MH", tmp) && tmp == vMH && x1_first(x0_3, "QI", tmp) && tmp == vQI &&
              x1_first(x0_3, "B", tmp) && tmp == vB && x1_first(x0_3, "HM", tmp) && tmp == vHM,
          "#18 slow tags: EV/QB/IDS omitted after 0.07 s pulse; MH/QI/B/HM retained");

    // t = 10.255 (>= 250 ms): 4 Hz ultra-slow tag (QI) now refreshes
    clk = 10.255;
    H.run_producers();
    std::string x0_3b = H.make_x1(clk);
    check(cQI == 2 && cMH == 5 && cQB == 5 && cSS == 5 && cHLD == 5,
          "#18 slow tags: QI refreshes after 250 ms; MH/QB/SS/HLD remain uncached");
    check(!x1_first(x0_3b, "EV", tmp) && !x1_first(x0_3b, "QB", tmp) && !x1_first(x0_3b, "IDS", tmp),
          "#18 slow tags: EV/QB/IDS remain omitted at 10.255 s");

    // Component 6: 5.0 s keyframe + phase staggering (HC=0.0, QB=1.3, EV=2.7, IDS=3.9)
    // t = 15.000 (+5.0 s, HC slot): QB/EV/IDS all still omitted (zero collision with HC!)
    clk = 15.000;
    H.run_producers();
    std::string x0_4 = H.make_x1(clk);
    check(!x1_first(x0_4, "QB", tmp) && !x1_first(x0_4, "EV", tmp) && !x1_first(x0_4, "IDS", tmp) &&
              x1_first(x0_4, "MH", tmp) && tmp == vMH,
          "#18 slow tags: at +5.0 s (HC slot), staggered QB/EV/IDS stay omitted");

    // t = 16.300 (+5.0 + 1.3): ONLY QB keyframes (pulses 0.07 s), EV and IDS still omitted
    clk = 16.300;
    H.run_producers();
    std::string x0_qb = H.make_x1(clk);
    check(x1_first(x0_qb, "QB", tmp) && tmp == vQB && !x1_first(x0_qb, "EV", tmp) && !x1_first(x0_qb, "IDS", tmp),
          "#18 slow tags: QB keyframes alone at +6.3 s (phase 1.3)");
    clk = 16.350;
    H.run_producers();
    std::string x0_qb_p = H.make_x1(clk);
    check(x1_first(x0_qb_p, "QB", tmp) && !x1_first(x0_qb_p, "EV", tmp) && !x1_first(x0_qb_p, "IDS", tmp),
          "#18 slow tags: QB continues pulsing within 0.07 s window");
    clk = 16.400;
    H.run_producers();
    std::string x0_qb_off = H.make_x1(clk);
    check(!x1_first(x0_qb_off, "QB", tmp) && !x1_first(x0_qb_off, "EV", tmp) && !x1_first(x0_qb_off, "IDS", tmp),
          "#18 slow tags: QB suppresses after 0.07 s pulse expires");

    // t = 17.700 (+5.0 + 2.7): ONLY EV keyframes, QB and IDS omitted
    clk = 17.700;
    H.run_producers();
    std::string x0_ev = H.make_x1(clk);
    check(x1_first(x0_ev, "EV", tmp) && tmp == vEV && !x1_first(x0_ev, "QB", tmp) && !x1_first(x0_ev, "IDS", tmp),
          "#18 slow tags: EV keyframes alone at +7.7 s (phase 2.7)");
    clk = 17.800;
    H.run_producers();
    std::string x0_ev_off = H.make_x1(clk);
    check(!x1_first(x0_ev_off, "EV", tmp) && !x1_first(x0_ev_off, "QB", tmp) && !x1_first(x0_ev_off, "IDS", tmp),
          "#18 slow tags: EV suppresses after 0.07 s pulse expires");

    // t = 18.900 (+5.0 + 3.9): ONLY IDS keyframes, QB and EV omitted
    clk = 18.900;
    H.run_producers();
    std::string x0_ids = H.make_x1(clk);
    check(x1_first(x0_ids, "IDS", tmp) && tmp == vIDS && !x1_first(x0_ids, "QB", tmp) && !x1_first(x0_ids, "EV", tmp),
          "#18 slow tags: IDS keyframes alone at +8.9 s (phase 3.9)");
    clk = 19.000;
    H.run_producers();
    std::string x0_ids_off = H.make_x1(clk);
    check(!x1_first(x0_ids_off, "IDS", tmp) && !x1_first(x0_ids_off, "QB", tmp) && !x1_first(x0_ids_off, "EV", tmp),
          "#18 slow tags: IDS suppresses after 0.07 s pulse expires");

    // Second cycle steady 5.0 s period: QB fires again at 16.3 + 5.0 = 21.3 alone
    clk = 21.200;
    H.run_producers();
    std::string x0_qb2_pre = H.make_x1(clk);
    check(!x1_first(x0_qb2_pre, "QB", tmp) && !x1_first(x0_qb2_pre, "EV", tmp) && !x1_first(x0_qb2_pre, "IDS", tmp),
          "#18 slow tags: steady-state QB still omitted at 21.2 s");
    clk = 21.300;
    H.run_producers();
    std::string x0_qb2 = H.make_x1(clk);
    check(x1_first(x0_qb2, "QB", tmp) && !x1_first(x0_qb2, "EV", tmp) && !x1_first(x0_qb2, "IDS", tmp),
          "#18 slow tags: steady-state QB keyframes on exact 5.0 s period at 21.3 s");
    clk = 21.400;
    H.run_producers();
    (void)H.make_x1(clk);

    // Change IDS payload at t = 21.600 (> 100 ms): emits immediately without phase delay, pulses 0.07 s
    vIDS = "V;ep1;2|E;1.1;0;1;Med;2;0;0;0;m";
    clk = 21.600;
    H.run_producers();
    std::string x0_7 = H.make_x1(clk);
    check(x1_first(x0_7, "IDS", tmp) && tmp == vIDS && !x1_first(x0_7, "EV", tmp) && !x1_first(x0_7, "QB", tmp),
          "#18 slow tags: changed IDS emits immediately without phase delay while EV/QB stay omitted");

    clk = 21.650;
    H.run_producers();
    std::string x0_7b = H.make_x1(clk);
    check(x1_first(x0_7b, "IDS", tmp) && tmp == vIDS && !x1_first(x0_7b, "EV", tmp) && !x1_first(x0_7b, "QB", tmp),
          "#18 slow tags: changed IDS continues pulsing during 0.07 s window");

    clk = 21.700;
    H.run_producers();
    std::string x0_7c = H.make_x1(clk);
    check(!x1_first(x0_7c, "IDS", tmp) && !x1_first(x0_7c, "EV", tmp) && !x1_first(x0_7c, "QB", tmp),
          "#18 slow tags: changed IDS suppresses after 0.07 s pulse expires");

    // Peer reconnect / session increment at t = 21.730 (< 100 ms since last run): refreshes all caches AND emits all
    int evBefore = cEV, qiBefore = cQI;
    H.vw[0].peer.p.sessions = 2;
    clk = 21.730;
    H.run_producers();
    std::string x0_8 = H.make_x1(clk);
    check(cEV == evBefore + 1 && cQI == qiBefore + 1,
          "#18 slow tags: peer session change bypasses both 100 ms and 250 ms producer caches");
    check(x1_first(x0_8, "EV", tmp) && tmp == vEV && x1_first(x0_8, "QB", tmp) && tmp == vQB &&
              x1_first(x0_8, "MH", tmp) && tmp == vMH && x1_first(x0_8, "IDS", tmp) && tmp == vIDS,
          "#18 slow tags: peer reconnect forces immediate keyframe without phase delay");

    // Hub mode per-view independence: view 1 reconnect emits to view 1 without forcing view 0
    Bridge Hub;
    Hub.sid = "501-1";
    Hub.nonce = "bb3344";
    Hub.ros.on = true;
    Hub.ros.max = 2;
    Hub.ros.seq = 1;
    Hub.vw[0].peer.p.state = Peer::up;
    Hub.vw[0].peer.p.live = true;
    Hub.vw[0].peer.p.id = "c0/1";
    Hub.vw[0].peer.p.sessions = 1;
    Hub.vw[1].peer.p.state = Peer::up;
    Hub.vw[1].peer.p.live = true;
    Hub.vw[1].peer.p.id = "c1/1";
    Hub.vw[1].peer.p.sessions = 1;
    Hub.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,bb3344"); }, "", false});
    Hub.own.push_back({Mod::x0, "EV", [] { return std::string("1,0;1:v0"); }, "", false});
    Hub.own.back().pv = [](int v) { return "1,0;1:v" + std::to_string(v); };
    Hub.own.push_back({Mod::x0, "IDS", [] { return std::string("V;ep;1"); }, "", false});

    clk = 20.0;
    Hub.run_producers();
    std::string hv0 = Hub.make_x1(clk);
    check(x1_first(hv0, "EV", tmp) && tmp == "1,0;1:v0" && Hub.vx1.size() == 1 && x1_first(Hub.vx1[0], "EV", tmp) &&
              tmp == "1,0;1:v1" && x1_first(Hub.vx1[0], "IDS", tmp) && tmp == "V;ep;1",
          "#18 hub: initial tick emits per-view EV and IDS to both views");

    clk = 20.5;
    Hub.vw[1].peer.p.sessions = 2; // only view 1 reconnected
    Hub.run_producers();
    std::string hv0_2 = Hub.make_x1(clk);
    check(!x1_first(hv0_2, "EV", tmp) && !x1_first(hv0_2, "IDS", tmp) && Hub.vx1.size() == 1 &&
              x1_first(Hub.vx1[0], "EV", tmp) && tmp == "1,0;1:v1" && x1_first(Hub.vx1[0], "IDS", tmp) &&
              tmp == "V;ep;1",
          "#18 hub: view 1 reconnect emits EV/IDS to view 1 only, keeping view 0 omitted");

    // Bridge::~Bridge() cleans up slow_map() on destruction (no memory/address-reuse leak).
    const size_t mapBefore = slow_map_size_for_test();
    {
        alignas(Bridge) unsigned char raw[sizeof(Bridge)];
        Bridge *b1 = new (raw) Bridge();
        b1->sid = "502-reuse";
        b1->nonce = "cc5566";
        b1->vw[0].peer.p.state = Peer::up;
        b1->vw[0].peer.p.live = true;
        b1->vw[0].peer.p.id = "c/1";
        b1->vw[0].peer.p.sessions = 1;
        b1->own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,cc5566"); }, "", false});
        b1->own.push_back({Mod::x0, "EV", [] { return std::string("1,0;1:evR"); }, "", false});
        clk = 30.0;
        b1->run_producers();
        std::string r1 = b1->make_x1(clk);
        check(x1_first(r1, "EV", tmp) && slow_map_size_for_test() == mapBefore + 1,
              "#18 slow_map: Bridge entry inserted on emit");
        clk = 30.3;
        b1->run_producers();
        std::string r2 = b1->make_x1(clk);
        check(!x1_first(r2, "EV", tmp), "#18 slow_map: entry suppresses after pulse before destruction");
        b1->~Bridge();
        check(slow_map_size_for_test() == mapBefore, "#18 slow_map: ~Bridge() erases entry on destruction");

        // Reconstruct at the exact same address with identical sid/nonce/tag at t=30.3 -> must emit fresh!
        Bridge *b2 = new (raw) Bridge();
        b2->sid = "502-reuse";
        b2->nonce = "cc5566";
        b2->vw[0].peer.p.state = Peer::up;
        b2->vw[0].peer.p.live = true;
        b2->vw[0].peer.p.id = "c/1";
        b2->vw[0].peer.p.sessions = 1;
        b2->own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,cc5566"); }, "", false});
        b2->own.push_back({Mod::x0, "EV", [] { return std::string("1,0;1:evR"); }, "", false});
        b2->run_producers();
        std::string r3 = b2->make_x1(clk);
        check(x1_first(r3, "EV", tmp) && tmp == "1,0;1:evR",
              "#18 slow_map: reused Bridge address starts clean and emits immediately");
        b2->~Bridge();
        check(slow_map_size_for_test() == mapBefore, "#18 slow_map: second ~Bridge() cleans up");
    }

    sched().clock = nullptr;
    fset("netrel", Val::I(1), "test");

    // Wave T3: Bridge::io_step idle mailbox path skips mb_last copy/memcmp while preserving peer silent/left + rapps
    {
        Bridge bi;
        bi.sid = "503-idle";
        bi.nonce = "idle55";
        double idle_clk = 10.0;
        sched().clock = [&] { return idle_clk; };
        fset("peersilent", Val::F(2.0), "t");
        fset("peerleft", Val::F(5.0), "t");
        std::string snap0 = "{\"v\":2,\"sid\":\"remote-idle\",\"f\":1,\"t\":10.0,\"x\":1,\"y\":2,\"z\":3,\"yaw\":0,"
                            "\"x1\":\"#H:client,v37,c1,Medium,rnonce\",\"need\":\"\",\"apps\":[],\"npcs\":[]}";
        int gets = 0;
        bi.mbox.on = [] { return true; };
        bi.mbox.put = [](std::string) {};
        bi.mbox.get = [&](std::string &out) {
            if (gets++ == 0)
            {
                out = snap0;
                return true;
            }
            return false;
        };
        Bridge::LocalIn L;
        L.ok = true;
        bi.io_step(L, idle_clk);
        check(bi.peer.p.state == Peer::up && !bi.peer.p.left && bi.reads == 1,
              "T3 idle mailbox: initial frame sets Peer::up");
        bi.rapps["a1"] = {"parts1", idle_clk};
        bi.vw[0].app_keys.push_back("a1");

        idle_clk = 11.0; // < peersilent (2.0), mbox.get returns false -> touch_idle_view refreshes rapps
        bi.io_step(L, idle_clk);
        check(bi.peer.p.state == Peer::up && bi.reads == 1 && bi.rapps["a1"].at == 11.0,
              "T3 idle mailbox: mbox.get=false refreshes rapps without re-parsing");

        idle_clk = 11.8;
        bi.io_step(L, idle_clk);
        idle_clk = 12.5; // >= peersilent (2.0) -> silent transition via touch_idle_view
        bi.io_step(L, idle_clk);
        check(bi.peer.p.state == Peer::silent && !bi.peer.p.left,
              "T3 idle mailbox: mbox.get=false triggers Peer::silent");

        for (int step = 0; step < 11; ++step)
        {
            idle_clk += 0.5;
            bi.io_step(L, idle_clk);
        } // 18.0 - 12.5 >= peerleft (5.0) -> left transition via touch_idle_view
        check(bi.peer.p.left, "T3 idle mailbox: mbox.get=false triggers Peer::left");
        sched().clock = nullptr;
    }
}

extern "C" void s2x_bridge_set_net_probe(bool (*fn)(int view, double *last_rx_age, bool *sx_busy));
extern "C" void s2x_bridge_set_lanes_probe(bool (*fn)(int view));

static double g_testRxAge = -1.0;
static bool g_testSxBusy = false;
static bool test_net_probe(int, double *age, bool *sx)
{
    if (age)
        *age = g_testRxAge;
    if (sx)
        *sx = g_testSxBusy;
    return true;
}

static void t_round9e_bridge()
{
    // #7 apps_out() 2-pass prioritization: non-QL equipment entries beat QL @x chunks under appsper budget
    {
        Bridge B;
        B.lapps["0_ql_1"] = {"p1", "0_ql_1", "{\"a\":\"0_ql_1\",\"mesh\":\"@x\",\"parts\":\"p1\"}", -100, 10.0};
        B.lapps["0_ql_2"] = {"p2", "0_ql_2", "{\"a\":\"0_ql_2\",\"mesh\":\"@x\",\"parts\":\"p2\"}", -100, 10.0};
        B.lapps["z_eq_1"] = {"eq", "z_eq_1", "{\"a\":\"z_eq_1\",\"mesh\":\"AK74\",\"parts\":\"\"}", -100, 10.0};
        int cnt = 0;
        std::string out = B.apps_out(10.5, 1, cnt);
        check(cnt == 1 && out.find("AK74") != std::string::npos && out.find("@x") == std::string::npos,
              "#7 apps_out: Pass 1 prioritizes non-QL equipment entry over QL @x chunks");
    }

    // #2 PeerMirror loading/stall guard via s2x_bridge_set_net_probe
    {
        s2x_bridge_set_net_probe(&test_net_probe);
        auto &B = bridge();
        B.vw[0] = Bridge::View{};
        Snap sn;
        sn.ok = true;
        sn.sid = "S1";
        sn.t = 1.0;
        sn.recv = 10.0;
        sn.x1raw = "#H:host,v37-b53,b205,Medium,BBB";
        B.vw[0].peer.update(sn, 10.1, 5.0, 60.0, "AAA");
        check(B.vw[0].peer.p.state == Peer::up, "#2 PeerMirror: initial fresh snap sets Peer::up");

        // Fresh rx_age keeps Peer::up even when snap.recv is stale (> 5s)
        g_testRxAge = 1.5;
        g_testSxBusy = false;
        B.vw[0].peer.update(sn, 16.0, 5.0, 60.0, "AAA");
        check(B.vw[0].peer.p.state == Peer::up, "#2 PeerMirror: fresh relay rx_age keeps Peer::up during load");

        // sx_busy keeps Peer::up even when rx_age is stale
        g_testRxAge = 20.0;
        g_testSxBusy = true;
        B.vw[0].peer.update(sn, 16.2, 5.0, 60.0, "AAA");
        check(B.vw[0].peer.p.state == Peer::up, "#2 PeerMirror: sx_busy keeps Peer::up");

        // Local stall dt > silent_s * 0.5 keeps Peer::up for that frame
        g_testRxAge = 20.0;
        g_testSxBusy = false;
        B.vw[0].peer.update(sn, 19.5, 5.0, 60.0, "AAA"); // dt = 3.3 > 2.5
        check(B.vw[0].peer.p.state == Peer::up, "#2 PeerMirror: local stall dt > silent_s*0.5 suppresses false silent");

        // When transport is truly dead and dt is normal, Peer transitions to silent and then left
        B.vw[0].peer.update(sn, 19.6, 5.0, 60.0, "AAA"); // dt = 0.1
        check(B.vw[0].peer.p.state == Peer::silent && !B.vw[0].peer.p.left,
              "#2 PeerMirror: dead transport transitions to Peer::silent");
        B.vw[0].peer.update(sn, 80.0, 5.0, 60.0, "AAA");
        check(B.vw[0].peer.p.left, "#2 PeerMirror: peerleft (60s) preserved when transport stays dead");
        s2x_bridge_set_net_probe(nullptr);
    }
}

static void t_round10b()
{
    // 1. Scheduler phase staggering for independent t100 (~8 slots) & t1000 (~24 slots) preserving ord:: groups.
    {
        auto &S = sched();
        const size_t base = S.rows.size();
        std::set<int> f100, f1000;
        int frameIdx = 0;
        std::vector<int> ordLog;
        every(Mod::x0, "ordA", Rate::t100, [&] { ordLog.push_back(1); }, ord::t100_joinTick);
        every(Mod::x0, "ordB", Rate::t100, [&] { ordLog.push_back(2); }, ord::t100_rbTick);
        for (int k = 0; k < 16; ++k)
        {
            std::string nm = "stag100_" + std::to_string(k);
            every(Mod::x0, nm.c_str(), Rate::t100, [&, k] { f100.insert(frameIdx); });
        }
        for (int k = 0; k < 24; ++k)
        {
            std::string nm = "stag1000_" + std::to_string(k);
            every(Mod::x0, nm.c_str(), Rate::t1000, [&, k] { f1000.insert(frameIdx); });
        }
        S.last = -1;
        S.aIo = 0;
        S.a50 = 0;
        double t0 = 500.0;
        S.tick(t0);
        for (int i = 1; i <= 6; ++i)
        {
            frameIdx = i;
            S.tick(t0 + i / 60.0);
        }
        check(f100.size() >= 5, "10B sched: independent t100 staggered across >=5 of first 6 frames (got " +
                                    std::to_string(f100.size()) + ")");
        for (int i = 7; i <= 60; ++i)
        {
            frameIdx = i;
            S.tick(t0 + i / 60.0);
        }
        check(f1000.size() >= 12, "10B sched: independent t1000 staggered across >=12 frames in 1s (got " +
                                      std::to_string(f1000.size()) + ")");
        bool ordOk = ordLog.size() >= 18 && (ordLog.size() % 2) == 0;
        for (size_t i = 0; i + 1 < ordLog.size(); i += 2)
            if (ordLog[i] != 1 || ordLog[i + 1] != 2)
                ordOk = false;
        check(ordOk, "10B sched: explicit ord:: group kept synchronous and ordered");
        drop_rows_from(base);
    }

    // 2. Decoupled io_urgent_p0: no a50 reset, emits "p0_only":1, ignores non-slane-0 producers, respects uiurgentp0.
    {
        fset("uiurgentp0", Val::I(1), "test");
        fset("iohz", Val::I(30), "test");
        Bridge &B = bridge();
        coop_session_reset();
        B.own.clear();
        B.ownv.clear();
        B.sid = "10b-p0";
        B.nonce = "p00001";
        int dCalls = 0, jCalls = 0;
        B.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,p00001"); }, "", false});
        B.own.push_back({Mod::x0, "D",
                         [&] {
                             ++dCalls;
                             return std::string("hit1");
                         },
                         "", false});
        B.own.push_back({Mod::x0, "J",
                         [&] {
                             ++jCalls;
                             return std::string("ev1");
                         },
                         "", false});
        std::vector<std::string> puts;
        B.mbox.on = [] { return true; };
        B.mbox.put = [&](std::string s) { puts.push_back(std::move(s)); };
        B.mbox.get = [](std::string &) { return false; };
        Bridge::LocalIn L;
        L.ok = true;
        L.x = 42.0;
        B.run_producers();
        B.io_step(L, 100.0);
        const int jAfterFull = jCalls;
        const int dAfterFull = dCalls;
        puts.clear();

        auto &S = sched();
        const size_t base = S.rows.size();
        int c50Calls = 0;
        every(Mod::x0, "c50_p0test", Rate::t50, [&] { ++c50Calls; });
        S.last = -1;
        S.aIo = 0;
        S.a50 = 0;
        S.ioUrgent = false;
        S.ioUrgentAt = -1e9;
        S.ioUrgentP0 = false;
        S.ioUrgentP0At = -1e9;
        S.tick(100.0);
        S.tick(100.020);
        const double a50Before = S.a50;
        const int c50Before = c50Calls;
        io_urgent_p0("dmg_out");
        S.tick(100.022);
        check(S.a50 > a50Before && std::abs(S.a50 - (a50Before + 0.002)) < 1e-6, "10B io_urgent_p0 does not reset a50");
        check(c50Calls == c50Before, "10B io_urgent_p0 does not trigger Rate::t50");
        check(puts.size() == 1 && puts[0].find("\"p0_only\":1") != std::string::npos &&
                  puts[0].find("#D:hit1") != std::string::npos && puts[0].find("#J:") == std::string::npos,
              "10B io_urgent_p0 emits p0_only=1 with slane=0 tags only");
        check(dCalls == dAfterFull + 1 && jCalls == jAfterFull, "10B io_urgent_p0 runs slane=0 producers only");
        S.tick(100.035);
        check(c50Calls == c50Before + 1, "10B Rate::t50 still fires on its own cadence after io_urgent_p0");

        fset("uiurgentp0", Val::I(0), "test");
        io_urgent_p0("fallback");
        check(S.ioUrgent && !S.ioUrgentP0, "10B uiurgentp0=0 falls back to io_urgent");
        S.ioUrgent = false;
        fset("uiurgentp0", Val::I(1), "test");

        drop_rows_from(base);
        coop_session_reset();
        B.own.clear();
        B.mbox = Bridge::Mbox{};
    }

    // 3. NetRel::out silent !peer_ok #RS suppression, if (known) intake, and idle #AS ++n suppression.
    {
        NetRel nr;
        std::string pid = "sp/silent";
        std::string o0 = nr.out("", 1.0, "#H:c,v,b,M,b10001#AS:b10001.1", &pid, true, "a10001", 120, 40, 6, 300, false);
        check(!nr.acked && nr.n == 1 && o0.find("#AS:a10001.1") != std::string::npos,
              "10B NetRel: initial tick sends #AS:a10001.1");
        std::string o1 =
            nr.out("", 1.05, "#H:c,v,b,M,b10001#AS:b10001.1#AK:a10001.1", &pid, true, "a10001", 120, 40, 6, 300, false);
        check(nr.acked && nr.n == 1 && o1.find("#AS:a10001.1") != std::string::npos,
              "10B NetRel: initial tick acks and keeps #AS:a10001.1");
        std::string o2 =
            nr.out("", 1.1, "#H:c,v,b,M,b10001#AS:b10001.1#AK:a10001.1", &pid, true, "a10001", 120, 40, 6, 300, false);
        std::string o3 =
            nr.out("", 2.5, "#H:c,v,b,M,b10001#AS:b10001.1#AK:a10001.1", &pid, true, "a10001", 120, 40, 6, 300, false);
        check(nr.n == 1 && o2 == o3 && o2.find("#AS:a10001.1") != std::string::npos,
              "10B NetRel: idle p.empty() with no nr_tag suppresses ++n churn");

        nr.out("#J:evA", 3.0, "#H:c,v,b,M,b10001#AS:b10001.1#AK:a10001.1", &pid, true, "a10001", 120, 40, 6, 300,
               false);
        std::string silentOut = nr.out("", 3.1, "#H:c,v,b,M,b10001", &pid, false, "a10001", 120, 40, 6, 300, false);
        check(silentOut.find("#RS:") == std::string::npos && nr.p.count("J=evA") == 1 && !nr.p["J=evA"].run,
              "10B NetRel: !peer_ok suppresses #RS: and sets qq.run=false");
        std::string gapIn = nr.out("#J:evGap", 3.2, "#H:c,v,b,M,b10001", &pid, false, "a10001", 120, 40, 6, 300, false);
        std::string gapFlush = nr.out("", 3.3, "#H:c,v,b,M,b10001", &pid, false, "a10001", 120, 40, 6, 300, false);
        check(gapIn.find("#RS:") == std::string::npos && gapFlush.find("#RS:") == std::string::npos &&
                  nr.p.count("J=evGap") == 1,
              "10B NetRel: if (known) buffers nr_tag during !peer_ok without emitting #RS:");
        std::string resumeOut = nr.out("", 3.4, "#H:c,v,b,M,b10001", &pid, true, "a10001", 120, 40, 6, 300, false);
        check(resumeOut.find("#RS:") != std::string::npos && resumeOut.find("J=evA") != std::string::npos &&
                  resumeOut.find("J=evGap") != std::string::npos && nr.p["J=evA"].run && nr.p["J=evGap"].run,
              "10B NetRel: resuming peer_ok emits buffered #RS: items and sets qq.run=true");
        int64_t nAck = nr.n;
        std::string ackMsg = "#H:c,v,b,M,b10001#AK:a10001." + std::to_string((long long)nAck);
        nr.out("", 3.5, ackMsg, &pid, true, "a10001", 120, 40, 6, 300, false);
        const int64_t nAfterAck = nr.n;
        nr.out("", 3.6, ackMsg, &pid, true, "a10001", 120, 40, 6, 300, false);
        check(nr.p.empty() && nr.n == nAfterAck, "10B NetRel: after ack drain, idle n stops incrementing again");
    }

    // 4. Bridge::take_in_view sets w.pending=true on s.x1 != w.snap.x1 without falsely bumping s.recv.
    {
        Bridge B;
        bool ch = false;
        B.take_in_view(0, "{\"v\":2,\"sid\":\"x1p\",\"t\":5.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"#H:c,v1,b1,Medium,n1\"}",
                       10.0, ch);
        check(ch && B.vw[0].snap.recv == 10.0, "10B take_in_view initial snap sets recv=10.0");
        B.vw[0].pending = false;
        B.take_in_view(
            0, "{\"v\":2,\"sid\":\"x1p\",\"t\":5.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"#H:c,v1,b1,Medium,n1#K:it1\"}",
            12.0, ch);
        check(!ch && B.vw[0].snap.recv == 10.0 && B.vw[0].pending,
              "10B take_in_view x1 change with same t sets w.pending=true without bumping s.recv");
        std::string gotK;
        B.cons.push_back({Mod::x0, "K", [&](std::string_view v, const Snap &) { gotK = std::string(v); }});
        B.dispatch_view(0);
        check(gotK == "it1" && !B.vw[0].pending, "10B dispatch_view fires on_tag on x1-driven pending");
    }

    // 5. SlowStore QO: 100 ms prod TTL + 5 s keyframe + 4.3 s phase + 70 ms pulse.
    {
        fset("netrel", Val::I(0), "test");
        double clk = 10.0;
        auto savedClock = sched().clock;
        sched().clock = [&] { return clk; };
        Bridge B;
        B.sid = "qo-1";
        B.nonce = "qq0001";
        int cQO = 0;
        B.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,qq0001"); }, "", false});
        B.own.push_back({Mod::x0, "QO",
                         [&] {
                             ++cQO;
                             return std::string("100,200,300");
                         },
                         "", false});
        B.run_producers();
        std::string x0 = B.make_x1(clk);
        std::string tmp;
        check(cQO == 1 && x1_first(x0, "QO", tmp) && tmp == "100,200,300", "10B QO emits on tick 0");
        clk = 10.05;
        B.run_producers();
        check(cQO == 1, "10B QO producer cached <100 ms");
        clk = 10.12;
        B.run_producers();
        std::string x1 = B.make_x1(clk);
        check(cQO == 2 && !x1_first(x1, "QO", tmp), "10B QO refreshes at >=100 ms and omits after 70 ms pulse");
        clk = 19.30;
        B.run_producers();
        std::string x2 = B.make_x1(clk);
        check(x1_first(x2, "QO", tmp) && tmp == "100,200,300", "10B QO keyframes at +9.3 s (phase 4.3)");
        sched().clock = savedClock;
        fset("netrel", Val::I(1), "test");
    }

    // 6. Flags::reset_to_default / x0::freset with !has_def, hostcfg ad/own, g_hc_hook, and sync_log_flags.
    {
        check(!freset("no_such_flag_xyz", "test"), "10B freset unknown returns false");
        fset("maxdist", Val::F(777.0), "test");
        check(freset("maxdist", "test") && fd("maxdist", -1) != 777.0, "10B freset restores default");
        check(!freset("maxdist", "test"), "10B freset when already default returns false");

        std::string sum;
        fset("beacon", Val::I(0), "test");
        in::flags().hc_adopt("beacon=2", "beacon", nullptr, "host1", sum);
        check(fi("beacon", -1) == 2 && in::flags().own["beacon"].integer() == 0, "10B hostcfg adopted beacon=2");
        check(freset("beacon", "console"), "10B freset resets own under hostcfg");
        check(fi("beacon", -1) == 2 && in::flags().own["beacon"].integer() == 1,
              "10B freset under hostcfg preserves adopted v while resetting own");
        in::flags().hc_give_back("test_end", "", nullptr);
        freset("beacon", "test");

        bool hookSet = false;
        Val hookVal;
        in::flags_set_hc_hook({
            [](const std::string &k, Val &out) {
                if (k == "beacon")
                {
                    out = Val::I(0);
                    return true;
                }
                return false;
            },
            [&](const std::string &k, const Val &v) {
                if (k == "beacon")
                {
                    hookSet = true;
                    hookVal = v;
                }
            },
        });
        fset("beacon", Val::I(2), "test");
        check(freset("beacon", "console") && hookSet && hookVal.integer() == 1 && fi("beacon", -1) == 2,
              "10B freset respects g_hc_hook without overwriting active adopted value");
        in::flags_set_hc_hook({});
        freset("beacon", "test");

        fset("nloglvl", Val::S("debug"), "test");
        check(log_level() == LogLevel::Debug, "10B nloglvl=debug sets Debug");
        check(freset("nloglvl", "test") && log_level() == LogLevel::Info,
              "10B freset nloglvl triggers sync_log_flags back to Info");
    }

    // 7. cmd_run_args, console_handle_fn + in_nola recursion guard, multi-line status_text.
    {
        std::string rArgs = in::cmd_run_args({"flags", "maxdist"});
        check(rArgs.rfind("maxdist=", 0) == 0, "10B cmd_run_args flags maxdist");
        in::console_handle_fn() = [](std::string_view full, std::string *reply) -> bool {
            if (reply)
                *reply = "echo:" + std::string(full) + "|rec:" + in::cmd_run("nola loop");
            return true;
        };
        std::string rRec = in::cmd_run("nola hello");
        in::console_handle_fn() = nullptr;
        check(rRec == "echo:nola hello|rec:error: recursive nola command",
              "10B console_handle_fn + in_nola recursion guard (" + rRec + ")");
        const size_t rowBase = sched().rows.size();
        every(Mod::x0, "stProbeA", Rate::frame, [] {});
        every(Mod::x0, "stProbeB", Rate::frame, [] {});
        const std::string stAll = in::status_text("all");
        check(stAll.find('\n') != std::string::npos && stAll.find("x0/stProbeA") != std::string::npos &&
                  stAll.find("x0/stProbeB") != std::string::npos,
              "10B status_text formats multi-line output");
        drop_rows_from(rowBase);
    }

    // 8. s2x_bridge_set_lanes_probe disables slow_should_emit_locked per-view while keeping slow_prod_ttl.
    {
        fset("netrel", Val::I(0), "test");
        double clk = 10.0;
        auto savedClock = sched().clock;
        sched().clock = [&] { return clk; };
        Bridge B;
        B.sid = "lanes-1";
        B.nonce = "aa2233";
        Roster ro;
        ro.on = true;
        ro.max = 2;
        ro.seq = 1;
        B.mbox.roster = [&](Roster &r) {
            r = ro;
            return true;
        };
        B.ros = ro;
        int cEV = 0;
        B.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,aa2233"); }, "", false});
        B.own.push_back({Mod::x0, "EV",
                         [&] {
                             ++cEV;
                             return std::string("1,0;1:evL");
                         },
                         "", false});
        s2x_bridge_set_lanes_probe([](int view) { return view == 0; });
        B.run_producers();
        std::string x0 = B.make_x1(clk);
        std::string tmp0, tmp1;
        check(cEV == 1 && x1_first(x0, "EV", tmp0) && !B.vx1.empty() && x1_first(B.vx1[0], "EV", tmp1),
              "10B lanes_probe: initial tick emits EV on both views");
        clk = 10.05;
        B.run_producers();
        check(cEV == 1, "10B lanes_probe: slow_prod_ttl still caches producer <100 ms");
        clk = 10.12;
        B.run_producers();
        std::string x2 = B.make_x1(clk);
        check(cEV == 2 && x1_first(x2, "EV", tmp0) && tmp0 == "1,0;1:evL" && !x1_first(B.vx1[0], "EV", tmp1),
              "10B lanes_probe: view 0 (peer_lanes=1) disables slow omission while view 1 (legacy) omits past 70 ms");
        s2x_bridge_set_lanes_probe(nullptr);
        sched().clock = savedClock;
        fset("netrel", Val::I(1), "test");
    }
}

extern "C" void s2x_io_set_oodle_dec(bool (*fn)(const void *src, size_t srcLen, void *dst, size_t rawLen));

namespace
{
void append_u8_pak(std::string &out, uint8_t v)
{
    out.push_back(static_cast<char>(v));
}
void append_u32_pak(std::string &out, uint32_t v)
{
    const char b[4] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu),
                       static_cast<char>((v >> 16) & 0xFFu), static_cast<char>((v >> 24) & 0xFFu)};
    out.append(b, 4);
}
void append_i32_pak(std::string &out, int32_t v)
{
    append_u32_pak(out, static_cast<uint32_t>(v));
}
void append_u64_pak(std::string &out, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<char>((v >> (i * 8)) & 0xFFu));
}
void append_fstr_pak(std::string &out, std::string_view s)
{
    append_i32_pak(out, static_cast<int32_t>(s.size() + 1));
    out.append(s.data(), s.size());
    out.push_back('\0');
}
std::string make_zlib_stored_block(std::string_view raw)
{
    std::string z;
    z.push_back(0x78);
    z.push_back(0x01);
    z.push_back(0x01); // BFINAL=1, BTYPE=00 (stored)
    const uint16_t n = static_cast<uint16_t>(raw.size());
    const uint16_t nn = static_cast<uint16_t>(~n);
    z.push_back(static_cast<char>(n & 0xFFu));
    z.push_back(static_cast<char>((n >> 8) & 0xFFu));
    z.push_back(static_cast<char>(nn & 0xFFu));
    z.push_back(static_cast<char>((nn >> 8) & 0xFFu));
    z.append(raw.data(), raw.size());
    const uint32_t a = nola::zlib::adler32(raw);
    z.push_back(static_cast<char>((a >> 24) & 0xFFu));
    z.push_back(static_cast<char>((a >> 16) & 0xFFu));
    z.push_back(static_cast<char>((a >> 8) & 0xFFu));
    z.push_back(static_cast<char>(a & 0xFFu));
    return z;
}
struct LegacyPakItem
{
    std::string path;
    bool compressed = false;
    uint64_t uncomp_sz = 0;
    uint32_t blk_sz = 0;
    std::vector<std::string> raw_or_comp_blocks;
};
std::string build_test_pak_legacy(uint32_t version, bool method_u8, int comp_slots, std::string_view method_name,
                                  std::string_view mount_point, const std::vector<LegacyPakItem> &items)
{
    std::string pak;
    struct RecMeta
    {
        uint64_t entry_off = 0;
        uint64_t comp_total = 0;
        std::vector<std::pair<int64_t, int64_t>> blocks;
    };
    std::vector<RecMeta> metas(items.size());
    const uint64_t fixed_sz = method_u8 ? 50ull : 53ull;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto &it = items[i];
        RecMeta &m = metas[i];
        m.entry_off = pak.size();
        const uint32_t method_idx = it.compressed ? 1u : 0u;
        for (const auto &b : it.raw_or_comp_blocks)
            m.comp_total += b.size();
        const uint64_t inline_hdr = fixed_sz + (method_idx ? (4ull + 16ull * it.raw_or_comp_blocks.size()) : 0ull);

        append_u64_pak(pak, 0);
        append_u64_pak(pak, it.compressed ? m.comp_total : it.uncomp_sz);
        append_u64_pak(pak, it.uncomp_sz);
        if (method_u8)
            append_u8_pak(pak, static_cast<uint8_t>(method_idx));
        else
            append_u32_pak(pak, method_idx);
        pak.append(20, '\0');
        if (it.compressed)
        {
            const uint64_t base = (version >= 5) ? 0ull : m.entry_off;
            uint64_t cur = base + inline_hdr;
            append_u32_pak(pak, static_cast<uint32_t>(it.raw_or_comp_blocks.size()));
            for (const auto &b : it.raw_or_comp_blocks)
            {
                const int64_t bs = static_cast<int64_t>(cur);
                cur += b.size();
                const int64_t be = static_cast<int64_t>(cur);
                m.blocks.push_back({bs, be});
                append_u64_pak(pak, static_cast<uint64_t>(bs));
                append_u64_pak(pak, static_cast<uint64_t>(be));
            }
        }
        append_u8_pak(pak, 0);
        append_u32_pak(pak, it.blk_sz);
        for (const auto &b : it.raw_or_comp_blocks)
            pak += b;
    }

    const uint64_t idx_off = pak.size();
    std::string idx;
    append_fstr_pak(idx, mount_point);
    append_i32_pak(idx, static_cast<int32_t>(items.size()));
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto &it = items[i];
        const auto &m = metas[i];
        const uint32_t method_idx = it.compressed ? 1u : 0u;
        append_fstr_pak(idx, it.path);
        append_u64_pak(idx, m.entry_off);
        append_u64_pak(idx, it.compressed ? m.comp_total : it.uncomp_sz);
        append_u64_pak(idx, it.uncomp_sz);
        if (method_u8)
            append_u8_pak(idx, static_cast<uint8_t>(method_idx));
        else
            append_u32_pak(idx, method_idx);
        idx.append(20, '\0');
        if (it.compressed)
        {
            append_u32_pak(idx, static_cast<uint32_t>(m.blocks.size()));
            for (const auto &blk : m.blocks)
            {
                append_u64_pak(idx, static_cast<uint64_t>(blk.first));
                append_u64_pak(idx, static_cast<uint64_t>(blk.second));
            }
        }
        append_u8_pak(idx, 0);
        append_u32_pak(idx, it.blk_sz);
    }
    const uint64_t idx_sz = idx.size();
    pak += idx;

    if (version >= 7)
        pak.append(16, '\0'); // Guid
    if (version >= 4)
        append_u8_pak(pak, 0); // bEncryptedIndex
    append_u32_pak(pak, 0x5A6F12E1u);
    append_u32_pak(pak, version);
    append_u64_pak(pak, idx_off);
    append_u64_pak(pak, idx_sz);
    pak.append(20, '\0'); // IndexHash
    for (int s = 0; s < comp_slots; ++s)
    {
        std::string slot(32, '\0');
        if (s == 0 && !method_name.empty())
            std::memcpy(slot.data(), method_name.data(), std::min<size_t>(method_name.size(), 31));
        pak += slot;
    }
    return pak;
}
std::string build_test_pak_v3(std::string_view mount_point, std::string_view entry_path, uint64_t uncomp_sz,
                              const std::string &payload_bytes)
{
    std::string pak;
    // Inline FPakEntry (53B) for uncompressed entry + payload
    const uint64_t entry_off = 0;
    append_u64_pak(pak, 0);
    append_u64_pak(pak, uncomp_sz);
    append_u64_pak(pak, uncomp_sz);
    append_u32_pak(pak, 0); // method = None
    pak.append(20, '\0');   // SHA1
    append_u8_pak(pak, 0);  // flags
    append_u32_pak(pak, 0); // block size
    pak.append(payload_bytes);

    const uint64_t idx_off = pak.size();
    std::string idx;
    append_fstr_pak(idx, mount_point);
    append_i32_pak(idx, 1);
    append_fstr_pak(idx, entry_path);
    append_u64_pak(idx, entry_off);
    append_u64_pak(idx, uncomp_sz);
    append_u64_pak(idx, uncomp_sz);
    append_u32_pak(idx, 0);
    idx.append(20, '\0');
    append_u8_pak(idx, 0);
    append_u32_pak(idx, 0);
    const uint64_t idx_sz = idx.size();
    pak += idx;

    // V3 Footer (44B)
    append_u32_pak(pak, 0x5A6F12E1u);
    append_u32_pak(pak, 3);
    append_u64_pak(pak, idx_off);
    append_u64_pak(pak, idx_sz);
    pak.append(20, '\0');
    return pak;
}
std::string build_test_pak_v11(std::string_view mount_point, std::string_view dir_name, std::string_view file_name,
                               std::string_view method_name, uint32_t blk_sz,
                               const std::vector<std::string> &comp_blocks, uint64_t uncomp_sz)
{
    std::string pak;
    const uint64_t entry_off = 0;
    const uint32_t method_idx = method_name.empty() ? 0u : 1u;
    uint64_t comp_total = 0;
    for (const auto &b : comp_blocks)
        comp_total += b.size();
    const uint64_t inline_hdr_sz = 53ull + (method_idx != 0 ? (4ull + 16ull * comp_blocks.size()) : 0ull);

    append_u64_pak(pak, 0);
    append_u64_pak(pak, method_idx ? comp_total : uncomp_sz);
    append_u64_pak(pak, uncomp_sz);
    append_u32_pak(pak, method_idx);
    pak.append(20, '\0');
    if (method_idx != 0)
    {
        append_u32_pak(pak, static_cast<uint32_t>(comp_blocks.size()));
        uint64_t cur = inline_hdr_sz;
        for (const auto &b : comp_blocks)
        {
            append_u64_pak(pak, cur);
            cur += b.size();
            append_u64_pak(pak, cur);
        }
    }
    append_u8_pak(pak, 0);
    append_u32_pak(pak, blk_sz);
    for (const auto &b : comp_blocks)
        pak += b;

    const uint64_t pdi_off = pak.size();
    std::string pdi;
    append_i32_pak(pdi, 1); // 1 dir
    append_fstr_pak(pdi, dir_name);
    append_i32_pak(pdi, 1); // 1 file
    append_fstr_pak(pdi, file_name);
    append_i32_pak(pdi, 0); // enc_off = 0
    pak += pdi;
    const uint64_t pdi_sz = pdi.size();

    std::string enc;
    uint32_t eflags = 0x80000000u | 0x40000000u | 0x20000000u | ((method_idx & 0x3Fu) << 23) |
                      ((static_cast<uint32_t>(comp_blocks.size()) & 0xFFFFu) << 6) | 0x3Fu;
    append_u32_pak(enc, eflags);
    append_u32_pak(enc, static_cast<uint32_t>(entry_off));
    append_u32_pak(enc, static_cast<uint32_t>(uncomp_sz));
    if (method_idx != 0)
    {
        append_u32_pak(enc, static_cast<uint32_t>(comp_total));
        if (comp_blocks.size() > 1)
        {
            for (const auto &b : comp_blocks)
                append_u32_pak(enc, static_cast<uint32_t>(b.size()));
        }
    }
    append_u32_pak(enc, blk_sz);

    const uint64_t idx_off = pak.size();
    std::string idx;
    append_fstr_pak(idx, mount_point);
    append_i32_pak(idx, 1);
    append_u64_pak(idx, 0); // PathHashSeed
    append_i32_pak(idx, 0); // has_phi = 0
    append_i32_pak(idx, 1); // has_pdi = 1
    append_u64_pak(idx, pdi_off);
    append_u64_pak(idx, pdi_sz);
    idx.append(20, '\0');
    append_i32_pak(idx, static_cast<int32_t>(enc.size()));
    idx += enc;
    const uint64_t idx_sz = idx.size();
    pak += idx;

    // V11 Footer (221B)
    pak.append(16, '\0');  // Guid
    append_u8_pak(pak, 0); // bEncryptedIndex
    append_u32_pak(pak, 0x5A6F12E1u);
    append_u32_pak(pak, 11);
    append_u64_pak(pak, idx_off);
    append_u64_pak(pak, idx_sz);
    pak.append(20, '\0'); // IndexHash
    for (int slot = 0; slot < 5; ++slot)
    {
        std::string s(32, '\0');
        if (slot == 0 && !method_name.empty())
            std::memcpy(s.data(), method_name.data(), std::min<size_t>(method_name.size(), 31));
        pak += s;
    }
    return pak;
}
bool mock_oodle_xor5a(const void *src, size_t srcLen, void *dst, size_t rawLen)
{
    if (!src || !dst || srcLen != rawLen)
        return false;
    const auto *sp = static_cast<const uint8_t *>(src);
    auto *dp = static_cast<uint8_t *>(dst);
    for (size_t i = 0; i < rawLen; ++i)
        dp[i] = sp[i] ^ 0x5Au;
    return true;
}
} // namespace

static void t_round11b(const std::wstring &dir)
{
    // 1. nola_tlv.h round-trip, unknown-tag skip, XXH64 tamper & truncation rejection.
    {
        nola::tlv::Writer w;
        w.write_u8(1, 0x7Fu);
        w.write_u16(2, 0x1234u);
        w.write_u32(3, 0xCAFEBABEu);
        w.write_u64(4, 0x0102030405060708ull);
        w.write_i32(5, -42);
        w.write_i64(6, -9000000000000LL);
        w.write_f32(7, 3.25f);
        w.write_f64(8, -125.5);
        w.write_str(9, "stalker2");
        w.write_str(0x9999u, "future_unknown_payload");

        auto frame = nola::tlv::pack_frame(w.bytes(), nola::tlv::kFlagCompressed);
        std::span<const uint8_t> body;
        uint16_t flags = 0;
        std::string err;
        check(nola::tlv::unpack_frame(frame, body, &flags, &err) && flags == nola::tlv::kFlagCompressed,
              "11B TLV unpack_frame succeeds: " + err);
        const std::vector<uint8_t> validBody(body.begin(), body.end());

        nola::tlv::Reader r(body);
        uint16_t tag = 0;
        std::span<const uint8_t> val;
        uint8_t vu8 = 0;
        uint16_t vu16 = 0;
        uint32_t vu32 = 0;
        uint64_t vu64 = 0;
        int32_t vi32 = 0;
        int64_t vi64 = 0;
        float vf32 = 0;
        double vf64 = 0;
        std::string vstr;
        int unknownSkipped = 0;
        while (r.next(tag, val))
        {
            if (tag == 1)
                nola::tlv::Reader::as_u8(val, vu8);
            else if (tag == 2)
                nola::tlv::Reader::as_u16(val, vu16);
            else if (tag == 3)
                nola::tlv::Reader::as_u32(val, vu32);
            else if (tag == 4)
                nola::tlv::Reader::as_u64(val, vu64);
            else if (tag == 5)
                nola::tlv::Reader::as_i32(val, vi32);
            else if (tag == 6)
                nola::tlv::Reader::as_i64(val, vi64);
            else if (tag == 7)
                nola::tlv::Reader::as_f32(val, vf32);
            else if (tag == 8)
                nola::tlv::Reader::as_f64(val, vf64);
            else if (tag == 9)
                vstr = std::string(nola::tlv::Reader::as_str(val));
            else
                ++unknownSkipped;
        }
        check(r.eof() && !r.corrupt() && unknownSkipped == 1 && vu8 == 0x7Fu && vu16 == 0x1234u &&
                  vu32 == 0xCAFEBABEu && vu64 == 0x0102030405060708ull && vi32 == -42 && vi64 == -9000000000000LL &&
                  vf32 == 3.25f && vf64 == -125.5 && vstr == "stalker2",
              "11B TLV Reader round-trip & unknown-tag skip");

        auto tampered = frame;
        tampered.back() ^= 0x01u;
        check(!nola::tlv::unpack_frame(tampered, body, nullptr, &err) && err == "bad_xxh64",
              "11B TLV rejects XXH64 mismatch");
        auto truncFrame = std::span<const uint8_t>(frame).first(frame.size() - 1);
        check(!nola::tlv::unpack_frame(truncFrame, body, nullptr, &err) && err == "bad_length",
              "11B TLV rejects truncated frame length");
        nola::tlv::Reader truncTlv(std::span<const uint8_t>(validBody).first(validBody.size() - 2));
        while (truncTlv.next(tag, val))
        {
        }
        check(truncTlv.corrupt(), "11B TLV Reader flags truncated record corrupt");
    }

    // 2. HotSessionHandoff shadow_path / shadow_epoch round-trip
    {
        x0::hot::HotSessionHandoff in;
        in.active = true;
        in.role = "host";
        in.world_loaded = true;
        in.hot_epoch = 7;
        in.target_gen = 99;
        in.shadow_path = "C:\\bridge\\hot_shadow.bin";
        in.shadow_epoch = 7;
        x0::hot::HotSessionHandoff out;
        check(x0::hot::handoff::deserialize(x0::hot::handoff::serialize(in), out) && out.shadow_epoch == 7 &&
                  out.shadow_path == in.shadow_path && out.hot_epoch == 7 && out.target_gen == 99,
              "11B HotSessionHandoff shadow fields round-trip");
    }

    // 3. s2m_oodle::decompress_block offline guards (4 MB cap, null args, no exe base)
    {
        uint8_t src[4]{1, 2, 3, 4};
        std::vector<uint8_t> dst(16, 0);
        std::string err;
        check(!s2m_oodle::decompress_block(nullptr, 4, dst.data(), 4, &err), "11B oodle null src rejected");
        check(!s2m_oodle::decompress_block(src, 4, dst.data(), s2m_oodle::kMaxDecompressBlockBytes + 1, &err) &&
                  err.find("4 MB") != std::string::npos,
              "11B oodle >4MB cap rejected");
        check(!s2m_oodle::decompress_block(src, 4, dst.data(), 8, &err) && !err.empty(),
              "11B oodle standalone test binary returns false cleanly without exe");
    }

    // 4. Pre-io negative-order frame row triggers same-frame io_step_p0 before order >= 0 rows
    {
        fset("uiurgentp0", Val::I(1), "test");
        fset("iohz", Val::I(30), "test");
        Bridge &B = bridge();
        coop_session_reset();
        B.own.clear();
        B.ownv.clear();
        B.sid = "11b-preio";
        B.nonce = "p11b01";
        B.own.push_back({Mod::x0, "H", [] { return std::string("#H:host,v37,c1,Medium,p11b01"); }, "", false});
        B.own.push_back({Mod::x0, "D", [] { return std::string("hit_same_frame"); }, "", false});
        std::vector<std::string> puts;
        B.mbox.on = [] { return true; };
        B.mbox.put = [&](std::string s) { puts.push_back(std::move(s)); };
        B.mbox.get = [](std::string &) { return false; };
        Bridge::LocalIn L;
        L.ok = true;
        L.x = 77.0;
        B.run_producers();
        B.io_step(L, 200.0);
        puts.clear();

        auto &S = sched();
        const size_t base = S.rows.size();
        bool preRan = false;
        bool postSawEmit = false;
        every(
            Mod::x0, "pre_io_urg", Rate::frame,
            [&] {
                if (!preRan)
                {
                    preRan = true;
                    io_urgent_p0("pre_io_hit");
                }
            },
            -10);
        every(
            Mod::x0, "post_io_chk", Rate::frame,
            [&] {
                if (preRan && !postSawEmit && !puts.empty())
                    postSawEmit = true;
            },
            10);
        S.last = -1;
        S.aIo = 0;
        S.a50 = 0;
        S.ioUrgent = false;
        S.ioUrgentP0 = false;
        S.tick(200.0);
        S.tick(200.005);
        check(preRan && postSawEmit && puts.size() == 1 && puts[0].find("#D:hit_same_frame") != std::string::npos &&
                  puts[0].find("\"p0_only\":1") != std::string::npos,
              "11B order=-10 pre-io row triggers same-frame io_step_p0 before order>=0 rows");
        check(std::abs(S.a50 - 0.005) < 1e-6, "11B pre-io io_urgent_p0 leaves a50 untouched");
        drop_rows_from(base);
        coop_session_reset();
        B.own.clear();
        B.mbox = Bridge::Mbox{};
    }

    // 5. mod_meta.tsv subsystem world/player resolution
    {
        std::string metaRes;
        check(data("mod_meta.tsv", metaRes) && metaRes.find("PIR_ModWorldSubSystem_Main_C\tworld") != std::string::npos,
              "11B mod_meta.tsv embedded in RCDATA");
        const auto toks = x0::modsub::resolve_world_deny_tokens(
            x0::modsub::kDefaultVaultModSubDeny,
            "# kind\ttarget\tmode\textra\n subsystem \tCustomWorldSub_C\t world \tmod\n"
            "subsystem\tCustomPlayerSub_C\tplayer\tmod\nsubsystem\tMWS_MCM_C\tplayer\tbuiltin\n");
        check(x0::modsub::is_denied("/Game/PIR_ModWorldSubSystem_Main_C", toks) &&
                  x0::modsub::is_denied("/Mod/CustomWorldSub_C", toks) &&
                  !x0::modsub::is_denied("/Mod/CustomPlayerSub_C", toks) &&
                  !x0::modsub::is_denied("/MCM/MWS_MCM_C", toks),
              "11B modsub resolves mod_meta.tsv world/player scopes");
    }

    // 6. In-Pak NOLA/ path matching, mount sort, V3/V11 Zlib & multi-block Oodle + L4->L3a->L2->L3b->L1
    {
        using namespace x0::overlay;
        std::string modOut, fileOut;
        check(extract_pak_nola_target("../../../", "Stalker2/Content/NOLA/CoolMod/s2u_kit.tsv", modOut, fileOut) &&
                  modOut == "CoolMod" && fileOut == "s2u_kit.tsv",
              "11B extract_pak_nola_target Stalker2/Content/NOLA/<Mod>/<file>");
        check(extract_pak_nola_target("../../../", "NOLA/ShortMod/mod_meta.tsv", modOut, fileOut) &&
                  modOut == "ShortMod" && fileOut == "mod_meta.tsv",
              "11B extract_pak_nola_target NOLA/<Mod>/<file>");
        check(extract_pak_nola_target("../../../", "Content/GameLite/ModGameData/PIR/NOLA/pup_actions.tsv", modOut,
                                      fileOut) &&
                  modOut == "PIR" && fileOut == "pup_actions.tsv",
              "11B extract_pak_nola_target ModGameData/<Mod>/NOLA/<file>");
        check(extract_pak_nola_target("../../../",
                                      "Stalker2/Mods/CoolPlugin/Content/GameLite/ModGameData/CoolMod/NOLA/mod_meta.tsv",
                                      modOut, fileOut) &&
                  modOut == "CoolMod" && fileOut == "mod_meta.tsv",
              "12 extract_pak_nola_target Stalker2/Mods/<Plugin>/Content/GameLite/ModGameData/<Mod>/NOLA/<file>");
        check(extract_pak_nola_target("../../../",
                                      "Mods/CoolPlugin/Content/GameLite/ModGameData/CoolMod/NOLA/pup_actions.tsv",
                                      modOut, fileOut) &&
                  modOut == "CoolMod" && fileOut == "pup_actions.tsv",
              "12 extract_pak_nola_target Mods/<Plugin>/Content/GameLite/ModGameData/<Mod>/NOLA/<file>");
        check(!extract_pak_nola_target("../../../",
                                       "Stalker2/Mods/CoolPlugin/Content/GameLite/ModGameData/CoolMod/NOLA/flags.tsv",
                                       modOut, fileOut),
              "12 extract_pak_nola_target ZoneKit blocks denied flags.tsv");
        check(!extract_pak_nola_target("../../../",
                                       "Stalker2/Mods//Content/GameLite/ModGameData/CoolMod/NOLA/mod_meta.tsv", modOut,
                                       fileOut),
              "12 extract_pak_nola_target ZoneKit rejects empty plugin");
        check(!extract_pak_nola_target("../../../", "Stalker2/Content/NOLA/CoolMod/flags.tsv", modOut, fileOut),
              "11B extract_pak_nola_target blocks denied flags.tsv");
        check(!extract_pak_nola_target("../../../", "Stalker2/Content/NOLA/CoolMod/sub/bad.tsv", modOut, fileOut),
              "11B extract_pak_nola_target rejects nested subdir");
        check(pak_mount_less("alpha.pak", "zzz.pak") && pak_mount_less("zzz.pak", "aaa_P.pak") &&
                  pak_mount_less("aaa_P.pak", "zzz_p.pak"),
              "11B UE5 mount sort non-_P alphabetical before *_P alphabetical");

        std::wstring root = dir + L"r11b_pak";
        rm_tree_test(root);
        std::wstring modsPak = root + L"\\~mods";
        std::wstring modDir = root + L"\\mod";
        CreateDirectoryW(root.c_str(), nullptr);
        CreateDirectoryW(modsPak.c_str(), nullptr);
        CreateDirectoryW(modDir.c_str(), nullptr);
        CreateDirectoryW((modDir + L"\\pack_data").c_str(), nullptr);
        CreateDirectoryW((modDir + L"\\mod_data").c_str(), nullptr);

        // V3 uncompressed: alpha.pak (mounts 1st)
        const std::string kitAlpha = "PakAlphaItem\t11\nSharedPak\t1\n";
        const std::string pakAlpha =
            build_test_pak_v3("../../../", "Stalker2/Content/NOLA/ModA/s2u_kit.tsv", kitAlpha.size(), kitAlpha);
        // V11 Zlib: beta_P.pak (mounts 2nd because _P)
        const std::string kitBeta = "SharedPak\t2\nPakBetaItem\t22\n";
        const std::string zBeta = make_zlib_stored_block(kitBeta);
        const std::string pakBeta = build_test_pak_v11("../../../", "Content/GameLite/ModGameData/ModB/NOLA/",
                                                       "s2u_kit.tsv", "Zlib", 65536, {zBeta}, kitBeta.size());
        // V11 multi-block Oodle: gamma_P.pak (mounts 3rd, splits 42B payload across 2 equal 21B CompressionBlocks,
        // dir_name without trailing '/' to exercise V11 PDI join)
        const std::string metaGamma = "subsystem\tPakGammaWorldSub_C\tworld\tmod123\n";
        const size_t splitAt = metaGamma.size() / 2;
        std::string blk0 = metaGamma.substr(0, splitAt), blk1 = metaGamma.substr(splitAt);
        for (char &c : blk0)
            c = static_cast<char>(static_cast<uint8_t>(c) ^ 0x5Au);
        for (char &c : blk1)
            c = static_cast<char>(static_cast<uint8_t>(c) ^ 0x5Au);
        const std::string pakGamma = build_test_pak_v11("../../../", "NOLA/ModC", "mod_meta.tsv", "Oodle",
                                                        static_cast<uint32_t>(splitAt), {blk0, blk1}, metaGamma.size());
        // Oversize >4 MB entry in V3 header must be safely skipped
        const std::string pakHuge =
            build_test_pak_v3("../../../", "NOLA/ModHuge/s2u_kit.tsv", 4ull * 1024ull * 1024ull + 1ull, "ignored");

        write_bin(modsPak + L"\\alpha.pak", pakAlpha, false);
        write_bin(modsPak + L"\\beta_P.pak", pakBeta, false);
        write_bin(modsPak + L"\\gamma_P.pak", pakGamma, false);
        write_bin(modsPak + L"\\huge.pak", pakHuge, false);

        s2x_io_set_oodle_dec(&mock_oodle_xor5a);
        set_overlay_dirs_for_test(modDir, modsPak);
        const std::string sig = overlay_pak_sig();
        reset_overlay_for_test();

        // Write Layer 2 for s2u_kit.tsv only (leaving mod_meta.tsv purely L4 -> L3a) and Layer 3b mod_data
        std::wstring packDir = modDir + L"\\pack_data\\" + u2w(sig);
        std::wstring looseDir = modDir + L"\\mod_data\\01_loose";
        CreateDirectoryW(packDir.c_str(), nullptr);
        CreateDirectoryW(looseDir.c_str(), nullptr);
        write_bin(packDir + L"\\s2u_kit.tsv", "PackWinItem\t50\nLooseTarget\t1\n", false);
        write_bin(looseDir + L"\\s2u_kit.tsv", "LooseTarget\t99\nLooseAdd\t5\n", false);

        set_overlay_dirs_for_test(modDir, modsPak);
        std::string gotMeta, gotKit;
        check(data("mod_meta.tsv", gotMeta) &&
                  gotMeta.find("subsystem\tPakGammaWorldSub_C\tworld\tmod123") != std::string::npos &&
                  gotMeta.find("PIR_ModWorldSubSystem_Main_C") != std::string::npos,
              "11B Pak V11 multi-block Oodle merges L4 -> L3a");
        check(data("s2u_kit.tsv", gotKit) && gotKit == "PackWinItem\t50\nLooseTarget\t99\nLooseAdd\t5\n",
              "11B L2 overrides L3a and L3b overlays on L2");

        // Now remove pack_data\s2u_kit.tsv so L3a (alpha.pak V3 + beta_P.pak V11 Zlib) flows through to L3b
        reset_overlay_for_test();
        DeleteFileW((packDir + L"\\s2u_kit.tsv").c_str());
        set_overlay_dirs_for_test(modDir, modsPak);
        std::string gotKitL3a;
        check(data("s2u_kit.tsv", gotKitL3a) && gotKitL3a.find("PakAlphaItem\t11") != std::string::npos &&
                  gotKitL3a.find("SharedPak\t2") != std::string::npos &&
                  gotKitL3a.find("SharedPak\t1") == std::string::npos &&
                  gotKitL3a.find("PakBetaItem\t22") != std::string::npos &&
                  gotKitL3a.find("LooseAdd\t5") != std::string::npos,
              "11B Pak V3 + V11 Zlib L3a mount order (beta_P wins over alpha) + L3b merge");

        // Layer 1 (data_file) wins over all
        const std::wstring s2xDataDir = bridge_dir() + L"s2x_data";
        CreateDirectoryW(s2xDataDir.c_str(), nullptr);
        write_bin(data_file(L"s2u_kit.tsv"), "L1DataWin\t777\n", false);
        std::string gotL1;
        check(data("s2u_kit.tsv", gotL1) && gotL1 == "L1DataWin\t777\n", "11B Layer 1 data_file wins over L3a/L2/L3b");
        remove_file(data_file(L"s2u_kit.tsv"));
        RemoveDirectoryW(s2xDataDir.c_str());

        reset_overlay_for_test();

        // Subtest: multi-file (entry_off > 0) Pak V4, V5 (relative block offsets), and V8A (u8 method, 189B footer)
        {
            std::wstring legRoot = dir + L"r11b_legacy_pak";
            rm_tree_test(legRoot);
            std::wstring legPaks = legRoot + L"\\~mods";
            std::wstring legMod = legRoot + L"\\mod";
            CreateDirectoryW(legRoot.c_str(), nullptr);
            CreateDirectoryW(legPaks.c_str(), nullptr);
            CreateDirectoryW(legMod.c_str(), nullptr);

            const std::string dummyPad(64, 'P');
            const std::string kitV4 = "PakV4Item\t4\n";
            const std::string pakV4 =
                build_test_pak_legacy(4, false, 0, "", "../../../",
                                      {{"Other/dummy_pad.bin", false, dummyPad.size(), 0, {dummyPad}},
                                       {"Stalker2/Content/NOLA/ModV4/s2u_kit.tsv", false, kitV4.size(), 0, {kitV4}}});

            const std::string kitV5Part1 = "PakV5ItemA\t5\n";
            const std::string kitV5Part2 = "PakV5ItemB\t6\n";
            const std::string kitV5 = kitV5Part1 + kitV5Part2;
            const std::string pakV5 =
                build_test_pak_legacy(5, false, 0, "Zlib", "../../../",
                                      {{"Other/dummy_v5.bin", false, dummyPad.size(), 0, {dummyPad}},
                                       {"NOLA/ModV5/s2u_kit.tsv",
                                        true,
                                        kitV5.size(),
                                        static_cast<uint32_t>(kitV5Part1.size()),
                                        {make_zlib_stored_block(kitV5Part1), make_zlib_stored_block(kitV5Part2)}}});

            const std::string kitV8a = "PakV8AItem\t8\n";
            const std::string pakV8a = build_test_pak_legacy(
                8, true, 4, "Zlib", "../../../",
                {{"Other/dummy_v8a.bin", false, dummyPad.size(), 0, {dummyPad}},
                 {"NOLA/ModV8A/s2u_kit.tsv", true, kitV8a.size(), 65536, {make_zlib_stored_block(kitV8a)}}});

            write_bin(legPaks + L"\\01_v4.pak", pakV4, false);
            write_bin(legPaks + L"\\02_v5.pak", pakV5, false);
            write_bin(legPaks + L"\\03_v8a_P.pak", pakV8a, false);

            set_overlay_dirs_for_test(legMod, legPaks);
            std::string gotLegKit;
            check(data("s2u_kit.tsv", gotLegKit) && gotLegKit.find("PakV4Item\t4") != std::string::npos &&
                      gotLegKit.find("PakV5ItemA\t5") != std::string::npos &&
                      gotLegKit.find("PakV5ItemB\t6") != std::string::npos &&
                      gotLegKit.find("PakV8AItem\t8") != std::string::npos,
                  "11B multi-file (entry_off>0) Pak V4 + V5 relative blocks + V8A u8 method");
            reset_overlay_for_test();
            rm_tree_test(legRoot);
        }

        s2x_io_set_oodle_dec(nullptr);
        rm_tree_test(root);
    }
}

static void t_pose_ring_and_iostamp()
{
    // 1. iostamp: make_body serializes L.at when iostamp=1 and falls back to t when iostamp=0.
    {
        Bridge b;
        Bridge::LocalIn L;
        L.ok = true;
        L.x = 123.0;
        L.y = 456.0;
        L.z = 78.0;
        L.at = 100.125;
        Cfg c_on = bridge_cfg();
        c_on.iostamp = true;
        const std::string body_on = b.make_body(L, 100.500, c_on);
        check(body_on.find("\"t\":100.125,") != std::string::npos,
              "iostamp: make_body uses L.at captured before producers when enabled");
        Cfg c_off = c_on;
        c_off.iostamp = false;
        const std::string body_off = b.make_body(L, 100.500, c_off);
        check(body_off.find("\"t\":100.500,") != std::string::npos,
              "iostamp: make_body falls back to io_step time t when disabled");
    }

    // 2. Wired pose_ring -> mbox.vpose -> Bridge::io_rx_drain_fast (view 0 + 3P view 1) -> Mover::ns_sample.
    {
        Bridge b;
        b.ros.on = true;
        b.ros.max = 3;
        b.ros.you = 1;
        b.ros.peers = {{1, "self-s", "up"}, {2, "peer-v1", "up"}};

        std::deque<PoseSample> q0, q1;
        b.mbox.on = [] { return true; };
        b.mbox.get = [](std::string &) { return false; };
        b.mbox.vget = [](int, std::string &) { return false; };
        b.mbox.vpose = [&](int v, PoseSample *out, size_t max_out) -> size_t {
            auto &q = (v == 0) ? q0 : q1;
            size_t n = 0;
            while (n < max_out && !q.empty())
            {
                out[n++] = q.front();
                q.pop_front();
            }
            return n;
        };

        auto snap_str = [](const std::string &sid, int f, double t, double x) {
            char buf[256];
            std::snprintf(buf, sizeof buf,
                          "{\"v\":2,\"sid\":\"%s\",\"f\":%d,\"t\":%.3f,\"x\":%.1f,\"y\":20.0,\"z\":30.0,\"vx\":60.0,"
                          "\"vy\":0.0,\"yaw\":10.0,\"pt\":0.0,\"x1\":\"\",\"apps\":[],\"npcs\":[]}",
                          sid.c_str(), f, t, x);
            return std::string(buf);
        };

        bool ch = false;
        b.take_in_view(0, snap_str("host-s", 1, 10.000, 100.0), 10.050, ch);
        b.take_in_view(1, snap_str("peer-v1", 1, 20.000, 500.0), 20.050, ch);
        const uint64_t h_host = nola::hash::xxh64("host-s", 6);
        const uint64_t h_p1 = nola::hash::xxh64("peer-v1", 7);

        // Enqueue 3 intermediate 60 Hz arrival-stamped poses on view 0 and 1 pose on view 1.
        for (int i = 1; i <= 3; ++i)
        {
            PoseSample ps;
            ps.f = 1 + i;
            ps.t = 10.000 + i * (1.0 / 60.0);
            ps.at_s = ps.t + 0.020; // exact arrival timestamp
            ps.x = 100.0 + i * 5.0;
            ps.y = 20.0;
            ps.z = 30.0;
            ps.vx = 300.0;
            ps.sid_hash = h_host;
            ps.pid = 0;
            ps.has_pos = true;
            q0.push_back(ps);
        }
        {
            PoseSample ps;
            ps.f = 2;
            ps.t = 20.050;
            ps.at_s = 20.065;
            ps.x = 540.0;
            ps.y = 20.0;
            ps.z = 30.0;
            ps.sid_hash = h_p1;
            ps.pid = 2;
            ps.has_pos = true;
            q1.push_back(ps);
        }

        // Drain on a delayed game-thread frame (+80 ms late): snap.recv must stay stamped at ps.at_s!
        const bool drained = b.io_rx_drain_fast(10.150);
        check(drained && std::fabs(b.vw[0].snap.recv - (10.000 + 3.0 / 60.0 + 0.020)) < 1e-6 && b.vw[0].snap.x == 115.0,
              "pose ring bridge: io_rx_drain_fast updates view 0 snap with exact arrival at_s");
        check(std::fabs(b.vw[1].snap.recv - 20.065) < 1e-6 && b.vw[1].snap.x == 540.0,
              "pose ring bridge: io_rx_drain_fast updates 3P view 1 snap with exact arrival at_s");

        // Drain intermediate poses into Mover::ns_sample and verify all 3 60 Hz points enter Mover::h.
        PoseSample out[16];
        const size_t n0 = b.drain_view_poses(0, out, 16);
        m01::lg::Ctx mctx;
        mctx.fl = [](const char *, double def) { return def; };
        mctx.fstr = [](const char *) { return std::string(); };
        mctx.log = [](const std::string &) {};
        m01::lg::Mover K;
        for (size_t i = 0; i < n0; ++i)
            m01::lg::ns_sample(mctx, K, out[i].x, out[i].y, out[i].z, (double)out[i].yaw, out[i].t, out[i].at_s,
                               out[i].vx, out[i].vy, 0.0, false);
        check(n0 == 3 && K.h.size() == 3 && K.T.has_value() && *K.T < 0.05,
              "pose ring -> Mover: 3 intermediate 60 Hz arrival-stamped poses feed Mover::h and K.T");

        // Subsequent JSON take_in_view for the same timestamp must preserve arrival-stamped recv (not overwrite with GT
        // t).
        const double saved_recv = b.vw[0].snap.recv;
        b.take_in_view(0, snap_str("host-s", 4, 10.050, 115.0), 10.250, ch);
        check(std::fabs(b.vw[0].snap.recv - saved_recv) < 1e-6,
              "pose ring bridge: subsequent JSON take_in_view preserves arrival-stamped recv");

        // Session change on view 0 clears buffered pose_q (no cross-session bleed).
        PoseSample stale_ps;
        stale_ps.f = 5;
        stale_ps.t = 10.100;
        stale_ps.at_s = 10.120;
        stale_ps.x = 120.0;
        stale_ps.sid_hash = h_host;
        stale_ps.has_pos = true;
        q0.push_back(stale_ps);
        b.io_rx_drain_fast(10.260);
        b.take_in_view(0, snap_str("host-s-new", 1, 1.000, 10.0), 10.300, ch);
        check(b.drain_view_poses(0, out, 16) == 0, "pose ring bridge: session sid change clears buffered poses");
    }
}

static void t_gt_assert()
{
    static std::atomic<int> calls{0};
    calls = 0;
    in::set_gt_assert_handler([](const char *, uint32_t, uint32_t) { ++calls; });
    in::set_game_thread_for_test(GetCurrentThreadId());
    assert_game_thread("t_on");
    check(calls == 0, "gt_assert silent on the game thread");
    std::thread([] { assert_game_thread("t_off"); }).join();
    check(calls == 1, "gt_assert fires once off the game thread");
    in::set_gt_assert_handler(nullptr);
    in::set_game_thread_for_test(0);
}

static void t_bridge_nonrecursive_mu()
{
    Bridge b;
    b.snapcbs.push_back({Mod::x0, [](const Snap &) {}, 0, false});
    check(b.cb_size(b.snapcbs) == 1, "Bridge cb_size reads count under mu");
    Bridge::SnapCb &first = b.cb_at(b.snapcbs, 0);
    check(first.m == Mod::x0 && !first.off, "Bridge cb_at returns the registered entry");
    b.snapcbs.push_back({Mod::x0, [](const Snap &) {}, 0, false});
    check(b.cb_size(b.snapcbs) == 2 && &b.cb_at(b.snapcbs, 0) == &first,
          "Bridge callback growth keeps earlier entries in place");
    // Producers, snapshot callbacks and consumers run with mu released; each re-enters Bridge::mu via cb_size.
    Bridge r;
    bool prodRan = false, snapRan = false, consRan = false;
    r.own.push_back({Mod::x0, "probe", [&]() -> std::string {
                         (void)r.cb_size(r.snapcbs);
                         prodRan = true;
                         return "v";
                     }});
    r.snapcbs.push_back({Mod::x0,
                         [&](const Snap &) {
                             (void)r.cb_size(r.snapcbs);
                             snapRan = true;
                         },
                         0, false});
    r.cons.push_back({Mod::x0, "K", [&](std::string_view, const Snap &) {
                          (void)r.cb_size(r.cons);
                          consRan = true;
                      }});
    bool ch = false;
    r.take_in_view(0, "{\"v\":2,\"sid\":\"x1p\",\"t\":5.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"#H:c,v1,b1,Medium,n1\"}",
                   10.0, ch);
    r.vw[0].pending = false;
    r.take_in_view(0,
                   "{\"v\":2,\"sid\":\"x1p\",\"t\":5.0,\"x\":1,\"y\":2,\"z\":3,\"x1\":\"#H:c,v1,b1,Medium,n1#K:it1\"}",
                   12.0, ch);
    r.run_producers();
    r.run_producers_p0();
    r.dispatch_view(0);
    check(prodRan, "Bridge run_producers runs the producer, which re-enters mu");
    check(snapRan, "Bridge dispatch_view runs the snap callback, which re-enters mu");
    check(consRan, "Bridge dispatch_view runs the consumer, which re-enters mu");
}

static size_t count_substr(const std::vector<std::string> &logs, const std::string &sub)
{
    size_t n = 0;
    for (auto &l : logs)
        if (l.find(sub) != std::string::npos)
            ++n;
    return n;
}

static void t_flags_unknown_key()
{
    // Before the default tables load, unknown keys are neither reported nor marked seen.
    flags_reset();
    std::vector<std::string> logs;
    flags().apply_text("natnpx=1\n", &logs, false);
    check(count_substr(logs, "flags.unknown") == 0, "unknown key not reported before tables load");

    flags_poll(0, true);
    logs.clear();
    flags().apply_text("natnpx=1\n", nullptr, false);
    flags().apply_text("natnpx=1\n", &logs, false);
    check(count_substr(logs, "flags.unknown key=natnpx near=natnpc") == 1,
          "near-miss key suggests natnpc; a logs-less call does not consume the warning");
    logs.clear();
    flags().apply_text("natnpx=1\n", &logs, false);
    check(count_substr(logs, "flags.unknown") == 0, "repeat unknown key is reported once");
    flags().apply_text("zzfarkey=1\n", &logs, false);
    check(count_substr(logs, "flags.unknown key=zzfarkey near=-") == 1, "distant unknown key reports near=-");

    flags_reset();
    flags_poll(0, true);
    logs.clear();
    flags().apply_text("natnpx=1\n", &logs, false);
    check(count_substr(logs, "flags.unknown key=natnpx") == 1, "unknown key re-arms after flags_reset()");
}

// Keys retired from flags.tsv stay in old flags.txt files; they are ignored with the deprecation note,
// never reported as unknown.
static void t_flags_retired_keys()
{
    flags_reset();
    flags_poll(0, true);
    std::vector<std::string> logs;
    flags().apply_text("pupanimfix=1\nqbkeypulse=0.15\nqcondre=5\n", &logs, false);
    for (const char *k : {"pupanimfix", "qbkeypulse", "qcondre"})
    {
        check(count_substr(logs, std::string("flags.deprecated key=") + k + " action=ignored") == 1,
              std::string("retired key logged once as deprecated: ") + k);
        check(flag(k).k == Val::nil, std::string("retired key never stored: ") + k);
    }
    check(count_substr(logs, "flags.unknown") == 0, "retired keys are not reported as unknown");
}

static void t_flags_private()
{
    flags_reset();
    flags_poll(0, true);

    // All 5 sensitive keys marked private=1; non-private keys (including steamice and logscrub) are 0.
    for (const char *k : {"coopsavedir", "eospeers", "netpeer", "steampeers", "steamtag"})
        check(flags().ent(k).priv, (std::string("private flag loaded: ") + k).c_str());
    check(!flags().ent("steamice").priv && flags().ent("steamice").v.integer() == 2,
          "steamice defaults to 2 and is not private");
    check(!flags().ent("logscrub").priv && flags().ent("logscrub").v.integer() == 1,
          "logscrub defaults to 1 and is not private");

    // FlagEnt copy constructor and copy assignment preserve priv.
    {
        FlagEnt a = flags().ent("netpeer");
        FlagEnt b;
        b = a;
        check(a.priv && b.priv, "FlagEnt copy ctor and operator= preserve priv");
    }

    // redact_flag_val redacts non-empty private values, preserves empty strings and public values.
    check(x0::redact_flag_val("netpeer", "203.0.113.42") == "<redacted>", "redact_flag_val redacts private value");
    check(x0::redact_flag_val("netpeer", "").empty(), "redact_flag_val keeps empty private value empty");
    check(x0::redact_flag_val("steamice", "2") == "2", "redact_flag_val keeps non-private value verbatim");

    auto no_leak = [](const std::vector<std::string> &logs, const char *secret) {
        for (const auto &l : logs)
            if (l.find(secret) != std::string::npos)
                return false;
        return true;
    };

    // apply_text + flags.dup redact private values in both lines= and win= and flags.change.
    std::vector<std::string> logs;
    flags().apply_text("netpeer=203.0.113.10\nnetpeer=203.0.113.20\nsteamtag=my-secret-tag\n", &logs, true);
    check(no_leak(logs, "203.0.113.10") && no_leak(logs, "203.0.113.20") && no_leak(logs, "my-secret-tag"),
          "apply_text and flags.dup never leak private values");
    check(count_substr(logs, "flags.dup key=netpeer") == 1 && count_substr(logs, "<redacted>") >= 3,
          "apply_text and flags.dup log <redacted> for private values");

    // set and reset_to_default redact private values.
    logs.clear();
    flags().set("coopsavedir", Val::S("CustomPrivateDir"), &logs, "console");
    flags().reset_to_default("coopsavedir", &logs, "console");
    check(no_leak(logs, "CustomPrivateDir") && no_leak(logs, "SaveGamesNOLA") && count_substr(logs, "<redacted>") >= 2,
          "set and reset_to_default redact private values");

    // hc_adopt, hc_match, hc_revert redact private values.
    logs.clear();
    std::string sum;
    flags().hc_adopt("steamtag=host-secret-tag", "steamtag", &logs, "p1", sum);
    flags().hc_adopt("steamtag=my-secret-tag", "steamtag", &logs, "p1", sum);
    flags().hc_adopt("steamtag=host-secret-tag2", "steamtag", &logs, "p1", sum);
    flags().hc_give_back("disconnect", "", &logs);
    check(no_leak(logs, "host-secret-tag") && no_leak(logs, "host-secret-tag2") && no_leak(logs, "my-secret-tag"),
          "hc_adopt, hc_match, and hc_revert never leak private values");

    // flags_role_switch redacts private values if a private key differs on role switch.
    logs.clear();
    flags().set("eospeers", Val::S("puid-secret-peer"), nullptr, "test");
    flags_role_switch(flags(), "client", &logs);
    check(no_leak(logs, "puid-secret-peer"), "flags_role_switch never leaks private values");

    flags_reset();
    flags_poll(0, true);
}

int main(int argc, char **argv)
{
    std::wstring dir = tmpdir();
    set_role_for_test("host", dir);
    if (argc >= 2 && std::string(argv[1]) == "defaults")
        return mode_defaults();
    if (argc >= 3 && std::string(argv[1]) == "flags")
        return mode_flags(argv[2], argc >= 4 && std::string(argv[3]) == "all");
    if (argc >= 3 && std::string(argv[1]) == "num")
        return mode_num(argv[2]);
    if (argc >= 3 && std::string(argv[1]) == "netrel")
        return mode_netrel(argv[2]);
    log_sink().out = [](const std::string &l) { g_log.push_back(l); };
    t_flags_poll(dir);
    t_flags_unknown_key();
    t_flags_retired_keys();
    t_flags_private();
    t_role(dir);
    t_hc_local(dir);
    t_log();
    t_diag();
    t_hash();
    t_parse();
    t_bye_and_reset();
    t_w43_parser_and_idx();
    t_sched();
    t_sched_rearm();
    t_seh_fault_ring();
    t_seh_ring_seq();
    t_seh_module_bounds();
    t_ref();
    t_data();
    t_bridge(dir);
    t_wire_bytes();
    t_state(dir);
    t_fake_pair();
    t_views();
    t_hub_tag();
    t_views_ur();
    t_x1_parser();
    t_x1_frame_rules();
    t_slow_x1_tags();
    t_round9e_bridge();
    t_round10b();
    t_round11b(dir);
    t_csave();
    t_flag_atomics_and_reentry();
    // Peer world state follows the net side's iw flag: loading while iw=0, in-world again on iw=1, and neither once
    // the peer is no longer live.
    {
        Bridge b;
        b.vw[0].peer.p.live = true;
        b.vw[0].peer.iw_loading = true;
        check(b.iw_loading(0) && !b.iw_in_world(0), "iw: iw=0 reads as loading, not in-world");
        b.vw[0].peer.iw_loading = false;
        check(b.iw_in_world(0) && !b.iw_loading(0), "iw: iw=1 reads as in-world, not loading");
        b.vw[0].peer.p.live = false;
        check(!b.iw_in_world(0) && !b.iw_loading(0), "iw: a dropped peer is neither in-world nor loading");
    }
    t_gt_assert();
    t_pose_ring_and_iostamp();
    t_bridge_nonrecursive_mu();
    t_io_atomic(dir);
    t_nola_fs_atomic(dir);
    t_overlay(dir);
    t_modsub();
    tc_tables(check, L"dev");
    remove_file(dir + L"flags.txt");
    RemoveDirectoryW(dir.c_str());
    std::printf("x0 selftest: %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
