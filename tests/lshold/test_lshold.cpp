#include "s2m_lshold_logic.h"
#include "s2m_loadscreen_logic.h"
#include <limits>
#include <string>
#include "s2m_solo_logic.h"
#include "s2m_wpkg.h"

#include <cstdio>

static int fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
}

static lsh::Gate ok()
{
    lsh::Gate g;
    g.flag = 1;
    g.sxjoin = 1;
    g.wpkg = 1;
    g.client = true;
    g.relay = true;
    g.joined = false;
    g.loadDelegate = true;
    g.loadBegan = true;
    g.code = 0;
    g.rawNum = 5000000;
    g.rawHead = 0xBB;
    return g;
}

int main()
{
    using lsh::Why;
    check(lsh::decide(ok()) == Why::hold, "joining client, load delegate, good raw: hold");
    {
        auto g = ok();
        g.flag = 0;
        check(lsh::decide(g) == Why::off, "lshold=0: stock");
    }
    {
        auto g = ok();
        g.sxjoin = 0;
        check(lsh::decide(g) == Why::off, "sxjoin=0: stock");
    }
    {
        auto g = ok();
        g.wpkg = 0;
        check(lsh::decide(g) == Why::off, "wpkg=0: stock");
    }
    {
        auto g = ok();
        g.client = false;
        check(lsh::decide(g) == Why::host, "host: stock");
    }
    {
        auto g = ok();
        g.relay = false;
        check(lsh::decide(g) == Why::norelay, "no relay (solo): stock");
    }
    {
        auto g = ok();
        g.joined = true;
        check(lsh::decide(g) == Why::joined, "already in the host session: later loads stock");
    }
    {
        auto g = ok();
        g.loadDelegate = false;
        check(lsh::decide(g) == Why::notload, "other delegate: stock");
    }
    {
        auto g = ok();
        g.loadBegan = false;
        check(lsh::decide(g) == Why::nobegin, "menu save read with no world load begun: stock");
    }
    {
        auto g = ok();
        g.loadBegan = false;
        g.loadDelegate = false;
        check(lsh::decide(g) == Why::notload, "other delegate wins over nobegin");
    }
    {
        auto g = ok();
        g.loadBegan = false;
        g.relay = false;
        check(lsh::decide(g) == Why::nobegin, "main-menu save read without a relay: nobegin, not logged as norelay");
    }
    {
        auto g = ok();
        g.loadDelegate = false;
        g.relay = false;
        g.joined = true;
        check(lsh::decide(g) == Why::notload, "other delegate with no relay: notload");
    }
    {
        auto g = ok();
        g.code = 6;
        check(lsh::decide(g) == Why::badbuf, "read error code: stock");
    }
    {
        auto g = ok();
        g.rawNum = 100;
        check(lsh::decide(g) == Why::badbuf, "tiny raw: stock");
    }
    {
        auto g = ok();
        g.rawHead = 0xBA;
        check(lsh::decide(g) == Why::badbuf, "raw without save version: stock");
    }
    {
        auto g = ok();
        g.rawHead = 0xBE;
        check(lsh::decide(g) == Why::hold && lsh::strip_wanted(g, 1), "game 26123434 save version be: held like bb");
    }
    {
        s2m_savefile::g_acceptU21 = false;
        auto g = ok();
        g.rawHead = 0xBE;
        check(lsh::decide(g) == Why::badbuf, "savebe=0: version be is stock again");
        s2m_savefile::g_acceptU21 = true;
    }

    check(lsh::strip_wanted(ok(), 1), "PL1 joining client world load: co-op bodies stripped");
    {
        auto g = ok();
        g.client = false;
        check(lsh::strip_wanted(g, 1), "PL1 host world load: stripped");
    }
    {
        auto g = ok();
        g.client = false;
        g.relay = false;
        check(lsh::strip_wanted(g, 1), "PL1 solo world load: stripped");
    }
    {
        auto g = ok();
        g.joined = true;
        check(lsh::strip_wanted(g, 1), "PL1 client reload inside the session: stripped");
    }
    {
        auto g = ok();
        g.flag = 0;
        g.sxjoin = 0;
        g.wpkg = 0;
        check(lsh::strip_wanted(g, 1), "PL1 strip does not depend on the hold flags");
    }
    check(!lsh::strip_wanted(ok(), 0), "PL1 ldstrip=0: save loads unchanged");
    {
        auto g = ok();
        g.loadBegan = false;
        check(!lsh::strip_wanted(g, 1), "PL1 main-menu save read: not stripped");
    }
    {
        auto g = ok();
        g.loadDelegate = false;
        check(!lsh::strip_wanted(g, 1), "PL1 other delegate: not stripped");
    }
    {
        auto g = ok();
        g.code = 6;
        check(!lsh::strip_wanted(g, 1), "PL1 read error: not stripped");
    }
    {
        auto g = ok();
        g.rawNum = 100;
        check(!lsh::strip_wanted(g, 1), "PL1 tiny raw: not stripped");
    }
    {
        auto g = ok();
        g.rawHead = 0xBA;
        check(!lsh::strip_wanted(g, 1), "PL1 not a save: not stripped");
    }
    check(lsh::step(10, 0, 120, 9, 20) == lsh::Step::wait, "in time, host sending: wait");
    check(lsh::step(121, 0, 120, 120, 20) == lsh::Step::timeout, "past lsholdwait: timeout");
    check(lsh::step(30, 0, 120, 5, 20) == lsh::Step::silent, "host silent 25 s: release");

    // host_wait_base pauses lsholdwait while Host is loading/held (slow SSD) up to hostMax
    {
        double wb = 100.0;
        wb = lsh::host_wait_base(250.0, 100.0, wb, true, 600.0);
        check(wb == 250.0 && lsh::step(250.0, wb, 120.0, 250.0, 20.0) == lsh::Step::wait,
              "R6-#13: slow host load (150s > 120s lsholdwait) pauses waitBase while Hw::loading");
        wb = lsh::host_wait_base(260.0, 100.0, wb, false, 600.0);
        check(wb == 250.0 && lsh::step(369.0, wb, 120.0, 369.0, 20.0) == lsh::Step::wait,
              "R6-#13: after host finishes loading, client gets full 120s lsholdwait window");
        check(lsh::step(371.0, wb, 120.0, 371.0, 20.0) == lsh::Step::timeout,
              "R6-#13: timeout triggers once 120s elapses after host stopped loading");
        wb = lsh::host_wait_base(750.0, 100.0, wb, true, 600.0);
        check(wb == 250.0, "R6-#13: hostMax cap stops advancing waitBase if host stuck loading > 600s");
    }
    {
        // A3-#1: control packets keep rxAt fresh during slow host load
        double wb = 100.0;
        double rxAt = 100.0;
        for (double t = 110.0; t <= 260.0; t += 10.0)
        {
            wb = lsh::host_wait_base(t, 100.0, wb, true, 600.0);
            rxAt = t; // T_ROSTER / T_PEER keepalive advances rxAt
            check(lsh::step(t, wb, 120.0, rxAt, 20.0) == lsh::Step::wait,
                  "A3-#1: slow host load stays in Step::wait when rxAt advances");
        }
    }

    lsh::Ap a = lsh::parse_ap("#S2CA 1 abc123\nW\tabc123\n3\tq_a\n2\tq_b\n");
    check(a.stamped && a.cid && *a.cid == "abc123" && a.w && *a.w == "abc123" && a.n == 5,
          "stamped record with campaign");
    check(!lsh::is_other(a, "abc123", 1), "same campaign: not other");
    check(lsh::is_other(a, "zzz", 1), "other campaign: other");
    lsh::Ap b = lsh::parse_ap("#S2CA 1\n4\tq_a\n");
    check(b.stamped && !b.cid && b.n == 4 && lsh::is_other(b, "abc123", 0),
          "record without campaign and events: other");
    lsh::Ap c = lsh::parse_ap("#S2CA 1\r\n");
    check(!c.stamped && c.n == 0, "CR head is not the stamp");
    lsh::Ap d = lsh::parse_ap("");
    check(!d.cid && d.n == 0 && !lsh::is_other(d, "abc123", 0) && lsh::is_other(d, "abc123", 1),
          "no record: other only with cswc");
    lsh::Ap e = lsh::parse_ap("#S2CA 1 abc123\n7\tq_a\n");
    check(lsh::is_other(e, "abc123", 1) && !lsh::is_other(e, "abc123", 0),
          "no W line: other only with cswc (as n7boot)");
    {
        // NOLA_CDC1 client_applied.txt is s2m_wpkg::build_ap(env quest_log, kh, cid), so Host quest
        // catchup sees every historical event as applied (cli_n == kh) instead of replaying them.
        std::string qlog;
        for (int i = 0; i < 3302; ++i)
            qlog += std::to_string(i + 1) + ".5\t" + (i % 3 == 0 ? "dlg_a" : "tp_b") + "\r\n";
        int have = 0;
        std::string ap = s2m_wpkg::build_ap(qlog, 3302, "camp1", have);
        lsh::Ap pa = lsh::parse_ap(ap);
        check(have == 3302 && pa.stamped && pa.cid && *pa.cid == "camp1" && pa.n == 3302 &&
                  !lsh::is_other(pa, "camp1", 1),
              "11.1 cdc ap: 3302-event quest_log gives n == kh, same campaign");
        int haveCap = 0;
        lsh::Ap pc = lsh::parse_ap(s2m_wpkg::build_ap(qlog, 100, "camp1", haveCap));
        check(haveCap == 100 && pc.n == 100, "11.1 cdc ap: events past kh are not counted");
        int haveNone = 0;
        lsh::Ap pn = lsh::parse_ap(s2m_wpkg::build_ap("", 0, "", haveNone));
        check(haveNone == 0 && pn.stamped && pn.n == 0, "11.1 cdc ap: empty log + kh 0 stays a stamped empty record");
    }
    std::string wid = s2m_wpkg::world_id(lsh::epoch_ms());
    std::printf("     world request id now: %s\n", wid.c_str());
    check(wid.size() == 14 && s2m_wpkg::is_world_id(wid),
          "epoch-ms request id is a world request id (14 chars, '9' + 13 digits)");
    check(!s2m_wpkg::is_world_id(s2m_wpkg::world_id(13436890393406LL)),
          "the 15-char id of the live run (uptime-based wall_ms) is not a world id");
    check(s2m_wpkg::is_world_id(s2m_wpkg::world_id(1792398000000LL)), "2026 epoch ms gives a world id");

    using namespace solo;
    check(eff_mask(0x60f, polStock, false) == 0x60f, "solo game: stock mask");
    check(eff_mask(0x60f, polHost, false) == 0x60d, "co-op host: Auto masked");
    check(eff_mask(0x60f, polHost, true) == 0x60f, "co-op host, join autosave pass: Auto through");
    check(eff_mask(0x60d, polStock, true) == 0x60f,
          "join pass also beats a stock mask without Auto (HostNoAutoTypeSave pak)");
    check(eff_mask(0x60d, polStock, false) == 0x60d, "no pass: stock mask kept");
    check(eff_mask(0x60f, polClient, false) == 0x402, "client: Auto only");
    PassCount pc;
    count_pass(pc, false, kAutoType, true);
    count_pass(pc, true, 2, true);
    check(pc.asked == 0 && pc.allowed == 0, "only Auto asks inside the pass window count");
    count_pass(pc, true, kAutoType, false);
    count_pass(pc, true, kAutoType, true);
    check(pc.asked == 2 && pc.allowed == 1, "pass window counts CanSaveNow(Auto) asked/allowed");

    // M5.1 override_pos eligibility predicate (must not require peer.live during loading screen)
    auto ov_base = [] {
        lsh::OverridePosInput in;
        in.ok = true;
        in.has_pos = true;
        in.recv = 100.0;
        in.now = 104.5;
        in.x = 405000.0;
        in.y = 540000.0;
        in.z = 1200.0;
        return in;
    };
    check(lsh::override_pos_ok(ov_base()),
          "M5.1 override_pos: fresh snapshot with ok+has_pos activates even when peer.live=false");
    {
        auto in = ov_base();
        in.now = 100.0;
        check(lsh::override_pos_ok(in), "M5.1 override_pos: zero age (now == recv) is fresh");
    }
    {
        auto in = ov_base();
        in.now = 114.99;
        check(lsh::override_pos_ok(in), "M5.1 override_pos: 14.99s age is still fresh");
    }
    {
        auto in = ov_base();
        in.now = 115.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: >= 15s age is stale");
    }
    {
        auto in = ov_base();
        in.now = 130.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: 30s age is stale");
    }
    {
        auto in = ov_base();
        in.now = 99.5;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: negative age rejected");
    }
    {
        auto in = ov_base();
        in.recv = -1.0;
        in.now = 5.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: uninitialized recv=-1 rejected even when now-recv < 15");
    }
    {
        auto in = ov_base();
        in.ok = false;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: !sn.ok rejected");
    }
    {
        auto in = ov_base();
        in.has_pos = false;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: !sn.has_pos rejected");
    }
    {
        const double qnan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        {
            auto in = ov_base();
            in.x = qnan;
            check(!lsh::override_pos_ok(in), "M5.1 override_pos: NaN x rejected");
        }
        {
            auto in = ov_base();
            in.y = inf;
            check(!lsh::override_pos_ok(in), "M5.1 override_pos: +Inf y rejected");
        }
        {
            auto in = ov_base();
            in.z = -inf;
            check(!lsh::override_pos_ok(in), "M5.1 override_pos: -Inf z rejected");
        }
        {
            auto in = ov_base();
            in.now = qnan;
            check(!lsh::override_pos_ok(in), "M5.1 override_pos: NaN now rejected");
        }
        {
            auto in = ov_base();
            in.recv = inf;
            check(!lsh::override_pos_ok(in), "M5.1 override_pos: Inf recv rejected");
        }
    }
    {
        auto in = ov_base();
        in.x = 5000000.0;
        in.y = -5000000.0;
        in.z = -20000.0;
        check(lsh::override_pos_ok(in), "M5.1 override_pos: exact world min/xy bounds accepted");
    }
    {
        auto in = ov_base();
        in.z = 1000000.0;
        check(lsh::override_pos_ok(in), "M5.1 override_pos: exact world zMax bound accepted");
    }
    {
        auto in = ov_base();
        in.x = 5000001.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: x > kzxy rejected");
    }
    {
        auto in = ov_base();
        in.y = -5000001.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: y < -kzxy rejected");
    }
    {
        auto in = ov_base();
        in.z = -20001.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: z < killz rejected");
    }
    {
        auto in = ov_base();
        in.z = 1000001.0;
        check(!lsh::override_pos_ok(in), "M5.1 override_pos: z > kztop rejected");
    }

    // #16a: prefetch_valid / prefetch_expired window
    check(lsh::prefetch_valid("91760000000001", 100.0, 108.5), "#16a prefetch valid within 30s");
    check(lsh::prefetch_valid("91760000000001", 100.0, 129.9), "#16a prefetch valid at 29.9s");
    check(!lsh::prefetch_valid("91760000000001", 100.0, 130.0), "#16a prefetch expired at 30.0s");
    check(!lsh::prefetch_valid("", 100.0, 101.0), "#16a empty prefetch id rejected");
    check(!lsh::prefetch_valid("91760000000001", 105.0, 100.0), "#16a negative prefetch age rejected");
    check(!lsh::prefetch_expired("", 100.0, 150.0), "#16a empty prefetch id is not expired");
    check(!lsh::prefetch_expired("91760000000001", 100.0, 129.9), "#16a active prefetch is not expired");
    check(lsh::prefetch_expired("91760000000001", 100.0, 130.0), "#16a prefetch at 30.0s is expired");
    check(lsh::prefetch_expired("91760000000001", 105.0, 100.0), "#16a negative age prefetch is expired");

    // #16c: wpkg optional host_pos round-trip & backward compatibility
    {
        s2m_wpkg::Pkg p;
        p.id = "91760000000099";
        p.guid = "0123456789ABCDEF0123456789ABCDEF";
        p.cid = "campA";
        p.kh = 5;
        p.hs = 2;
        p.ap = "#S2CA 1 campA\nW\tcampA\n5\tQ1\n";
        p.data = "PAYLOAD_BYTES_12345";
        p.hasHostPos = true;
        p.hostPos[0] = 405000.5f;
        p.hostPos[1] = 540100.0f;
        p.hostPos[2] = 1200.5f;
        std::string blob = s2m_wpkg::pack(p);
        s2m_wpkg::Pkg out;
        std::string err;
        check(s2m_wpkg::parse(blob, out, err) && out.hasHostPos && std::fabs(out.hostPos[0] - 405000.5f) < 0.2f &&
                  std::fabs(out.hostPos[1] - 540100.0f) < 0.2f && std::fabs(out.hostPos[2] - 1200.5f) < 0.2f,
              "#16c wpkg host_pos round-trip");
        p.hasHostPos = false;
        std::string blobOld = s2m_wpkg::pack(p);
        s2m_wpkg::Pkg outOld;
        check(blobOld.find(" hpos=") == std::string::npos && s2m_wpkg::parse(blobOld, outOld, err) &&
                  !outOld.hasHostPos,
              "#16c wpkg without host_pos omits hpos and parses hasHostPos=false");
    }

    // #16c: leashm spawn rule (live host vs pkg host_pos fallback, within-leash vs out-of-leash)
    {
        lsh::SpawnPosInput sp;
        sp.hasHostLive = true;
        sp.hostLive[0] = 100000.0;
        sp.hostLive[1] = 200000.0;
        sp.hostLive[2] = 500.0;
        sp.hasHostPkg = true;
        sp.hostPkg[0] = 90000.0;
        sp.hostPkg[1] = 190000.0;
        sp.hostPkg[2] = 400.0;
        sp.sameCampaign = true;
        sp.hasClientPos = true;
        sp.clientPos[0] = 110000.0; // 100 m east of hostLive (within 350 m leash)
        sp.clientPos[1] = 200000.0;
        sp.clientPos[2] = 510.0;
        sp.leashM = 350.0;
        auto r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "client_leash" && std::fabs(r.pos[0] - 110000.0f) < 0.5f &&
                  std::fabs(r.pos[1] - 200000.0f) < 0.5f && std::fabs(r.pos[2] - 510.0f) < 0.5f &&
                  std::fabs(r.distM - 100.0) < 0.1,
              "#16c same campaign within leash keeps client saved coords");

        // Exact boundary (350 m = 35000 cm) still keeps client coords
        sp.clientPos[0] = 135000.0;
        r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "client_leash" && std::fabs(r.pos[0] - 135000.0f) < 0.5f,
              "#16c exact 350 m boundary keeps client saved coords");

        // Out of leash (351 m > 350 m) patches to Host live coords
        sp.clientPos[0] = 135100.0;
        r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "host_live" && std::fabs(r.pos[0] - 100000.0f) < 0.5f &&
                  std::fabs(r.pos[1] - 200000.0f) < 0.5f && std::fabs(r.pos[2] - 500.0f) < 0.5f,
              "#16c out of leash (351 m) patches to host live coords");

        // Cold join (no live host snapshot) falls back to package host_pos and applies leashm
        sp.hasHostLive = false;
        sp.clientPos[0] = 95000.0; // 50 m from hostPkg (90000, 190000) -> 111.8 m <= 350 m
        sp.clientPos[1] = 200000.0;
        r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "client_leash" && std::fabs(r.pos[0] - 95000.0f) < 0.5f,
              "#16c cold join with pkg host_pos within leash keeps client coords");

        sp.clientPos[0] = 200000.0; // 1100 m away from hostPkg -> out of leash -> host_pkg
        r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "host_pkg" && std::fabs(r.pos[0] - 90000.0f) < 0.5f &&
                  std::fabs(r.pos[1] - 190000.0f) < 0.5f && std::fabs(r.pos[2] - 400.0f) < 0.5f,
              "#16c cold join out of leash patches to pkg host_pos");

        // Different campaign ignores client coords even if 10 m away
        sp.sameCampaign = false;
        sp.clientPos[0] = 91000.0;
        sp.clientPos[1] = 190000.0;
        r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "host_pkg" && std::fabs(r.pos[0] - 90000.0f) < 0.5f,
              "#16c different campaign patches to host_pkg even if close");

        // No valid client coords patches to host
        sp.sameCampaign = true;
        sp.hasClientPos = false;
        r = lsh::decide_spawn_pos(sp);
        check(r.hasPos && std::string(r.src) == "host_pkg" && std::fabs(r.pos[0] - 90000.0f) < 0.5f,
              "#16c missing client coords patches to host_pkg");

        // Neither live nor pkg host pos -> no override
        sp.hasHostPkg = false;
        r = lsh::decide_spawn_pos(sp);
        check(!r.hasPos && std::string(r.src) == "none", "#16c no host pos -> no override");

        // A1 #1: allowClientPos=false (wspos=0 or hostProgressed) always spawns at Host live/pkg coords
        {
            lsh::SpawnPosInput g;
            g.hasHostLive = true;
            g.hostLive[0] = 100000.0;
            g.hostLive[1] = 200000.0;
            g.hostLive[2] = 500.0;
            g.hasHostPkg = true;
            g.hostPkg[0] = 90000.0;
            g.hostPkg[1] = 190000.0;
            g.hostPkg[2] = 400.0;
            g.sameCampaign = true;
            g.allowClientPos = false;
            g.hasClientPos = true;
            g.clientPos[0] = 100500.0; // only 5 m away, same Z
            g.clientPos[1] = 200000.0;
            g.clientPos[2] = 500.0;
            auto out = lsh::decide_spawn_pos(g);
            check(out.hasPos && std::string(out.src) == "host_live" && std::fabs(out.pos[0] - 100000.0f) < 0.5f &&
                      std::fabs(out.pos[1] - 200000.0f) < 0.5f && std::fabs(out.pos[2] - 500.0f) < 0.5f,
                  "A1#1 allowClientPos=false forces host_live even within leash");

            g.hasHostLive = false;
            out = lsh::decide_spawn_pos(g);
            check(out.hasPos && std::string(out.src) == "host_pkg" && std::fabs(out.pos[0] - 90000.0f) < 0.5f &&
                      std::fabs(out.pos[1] - 190000.0f) < 0.5f && std::fabs(out.pos[2] - 400.0f) < 0.5f,
                  "A1#1 allowClientPos=false forces host_pkg when host_live absent");
        }

        // A1 #1: vertical dZ tolerance (25 m = 2500 cm) keeps surface client from sticking above underground host
        {
            lsh::SpawnPosInput g;
            g.hasHostLive = true;
            g.hostLive[0] = 100000.0;
            g.hostLive[1] = 200000.0;
            g.hostLive[2] = -3000.0; // underground lab
            g.sameCampaign = true;
            g.allowClientPos = true;
            g.hasClientPos = true;
            g.clientPos[0] = 101000.0; // 10 m horizontally (well within 350 m leash)
            g.clientPos[1] = 200000.0;
            g.clientPos[2] = -500.0; // exact 2500 cm (25 m) vertical diff -> accepted
            auto out = lsh::decide_spawn_pos(g);
            check(out.hasPos && std::string(out.src) == "client_leash" && std::fabs(out.pos[2] - (-500.0f)) < 0.5f,
                  "A1#1 exact 25 m vertical delta keeps client_leash");

            g.clientPos[2] = -499.0; // 2501 cm (> 25 m) -> rejected to host_live
            out = lsh::decide_spawn_pos(g);
            check(out.hasPos && std::string(out.src) == "host_live" && std::fabs(out.pos[0] - 100000.0f) < 0.5f &&
                      std::fabs(out.pos[2] - (-3000.0f)) < 0.5f,
                  "A1#1 vertical delta > 25 m above host forces host_live");

            g.clientPos[2] = -5600.0; // 2600 cm below host -> rejected to host_live
            out = lsh::decide_spawn_pos(g);
            check(out.hasPos && std::string(out.src) == "host_live" && std::fabs(out.pos[2] - (-3000.0f)) < 0.5f,
                  "A1#1 vertical delta > 25 m below host forces host_live");

            g.clientPos[2] = -3000.0;
            g.maxDzCm = -1.0; // invalid negative maxDzCm rejects client_leash
            out = lsh::decide_spawn_pos(g);
            check(out.hasPos && std::string(out.src) == "host_live", "A1#1 negative maxDzCm forces host_live");
        }
    }

    // R7.1: lshold holds take_pkg() on Hw::loading / Hw::held, never on Hw::none (maxclients=1) or Hw::up
    {
        check(lsx::host_ok(lsx::Hw::none) && !lsx::host_loading(lsx::Hw::none),
              "R7.1: Hw::none (maxclients=1 / no roster) never holds take_pkg");
        check(lsx::host_ok(lsx::Hw::up) && !lsx::host_loading(lsx::Hw::up), "R7.1: Hw::up allows take_pkg");
        check(!lsx::host_ok(lsx::Hw::loading) && lsx::host_loading(lsx::Hw::loading),
              "R7.1: Hw::loading holds take_pkg even when pkg state=ready");
        check(!lsx::host_ok(lsx::Hw::held) && lsx::host_loading(lsx::Hw::held),
              "R7.1: Hw::held holds take_pkg even when pkg state=ready");
        double wb = lsh::host_wait_base(180.0, 100.0, 100.0, lsx::host_loading(lsx::Hw::held), 600.0);
        check(wb == 180.0 && lsh::step(180.0, wb, 120.0, 180.0, 20.0) == lsh::Step::wait,
              "R7.1: host_wait_base extends lsholdwait while host_loading(Hw::held)");
    }

    // L5: the tick runs the engine save deserialize on the GameThread (~6.1 s in the 12:44:00.454 join), so
    // the hold must stay single-shot and the mod must keep reporting "busy" for the whole deserialize.
    {
        using lsh::Kind;
        check(lsh::next_kind(lsh::TickIn{false, false, 0}) == Kind::idle, "L5: no hold ticks the join tracking only");
        check(lsh::next_kind(lsh::TickIn{false, true, 1}) == Kind::idle,
              "L5: a released hold never resumes again even with a published job");
        check(lsh::next_kind(lsh::TickIn{true, false, 0}) == Kind::hold, "L5: holding without a worker polls the host");
        check(lsh::next_kind(lsh::TickIn{true, true, 0}) == Kind::spliceWait,
              "L5: worker running keeps the hold parked");
        check(lsh::next_kind(lsh::TickIn{true, true, 1}) == Kind::spliceReady,
              "L5: spliced save is applied exactly once");
        check(lsh::next_kind(lsh::TickIn{true, true, 2}) == Kind::spliceFail,
              "L5: failed splice releases the own save");
        check(lsh::next_kind(lsh::TickIn{true, true, -3}) == Kind::spliceFail, "L5: any non-1 job state is a failure");

        check(!lsh::busy(lsh::BusyIn{false, false}), "L5: idle client is not busy");
        check(lsh::busy(lsh::BusyIn{true, false}), "L5: holding the join load is busy");
        check(lsh::busy(lsh::BusyIn{false, true}),
              "L5: the engine deserialize right after release is still busy (watchdog loading gate, no bogus hang)");
        check(lsh::busy(lsh::BusyIn{true, true}), "L5: hold plus deserialize is busy");

        check(lsh::fits_in_place((const void *)0x1000, 4096, 4096), "L5: payload equal to the engine buffer fits");
        check(lsh::fits_in_place((const void *)0x1000, 4096, 1), "L5: small payload fits");
        check(!lsh::fits_in_place((const void *)0x1000, 4096, 4097),
              "L5: payload past the engine buffer is not installed");
        check(!lsh::fits_in_place(nullptr, 4096, 16), "L5: no engine buffer means no in-place install");
        check(!lsh::fits_in_place((const void *)0x1000, 0, 16), "L5: zero capacity means no in-place install");
        check(!lsh::fits_in_place((const void *)0x1000, 10, 0), "L5: empty payload is not installed");
    }

    {
        // Rejoin timeline: the start of the save transfer is the first sample pair that shows a bulk packet rate.
        check(lsh::tx_burst(1000, 10.0, 1200, 10.5), "L6: 400 packets/s is a transfer");
        check(!lsh::tx_burst(1000, 10.0, 1030, 10.5), "L6: ordinary traffic (60 packets/s) is not");
        check(!lsh::tx_burst(1000, 10.0, 1100, 10.1), "L6: a window shorter than a quarter second is not judged");
        check(!lsh::tx_burst(1000, 0.0, 9000, 10.5), "L6: no previous sample means no verdict");
        check(!lsh::tx_burst(9000, 10.0, 1000, 10.5), "L6: a counter that went backwards (new session) is ignored");
    }

    {
        // Quickslot restore log fields: one logfmt tail per load, whatever happened.
        const std::optional<std::array<std::string, 4>> q = std::array<std::string, 4>{"Medkit", "", "Water", "Vodka"};
        check(lsh::quick_note("patched", "patched", q) == "act=patched slots=Medkit,-,Water,Vodka",
              "L7: a patched restore lists the four slots and repeats no reason");
        check(lsh::quick_note("none", "no_record", std::nullopt) == "act=none why=no_record slots=-,-,-,-",
              "L7: no record: reason, no slots");
        check(lsh::quick_note("fail", "name table is not the save tail", q) ==
                  "act=fail why=name_table_is_not_the_save_tail slots=Medkit,-,Water,Vodka",
              "L7: a refusal reason is one logfmt word");
        check(std::string(lsh::quick_missing_why(false, true)) == "splice_donor" &&
                  std::string(lsh::quick_missing_why(true, true)) == "legacy_package" &&
                  std::string(lsh::quick_missing_why(true, false)) == "no_record",
              "L7: a load without a record says whether it was a splice, the legacy package or a missing record");
        check(std::string(s2m_savefile::quick_act(true, "patched")) == "patched" &&
                  std::string(s2m_savefile::quick_act(true, "unchanged")) == "none" &&
                  std::string(s2m_savefile::quick_act(false, "anything")) == "fail",
              "L7: patch results map to patched, none and fail");
    }

    std::printf("%s %d fail(s)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
