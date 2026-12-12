#include "s2m_bodies_logic.h"
#include "s2m_bodies_tp_logic.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace lg = m01::lg;

static int fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
    else
        std::printf("ok   %s\n", what);
}

static bool is(const char *a, const char *b)
{
    return a && b ? std::strcmp(a, b) == 0 : a == b;
}

int main()
{
    check(is(lg::view_why(false, 1, 1, false, false, false), "no_hub"), "single mode: views 1..3 closed with no hub");
    check(is(lg::view_why(false, 0, 1, true, false, false), "no_hub"), "single mode reason is only used for v>0");
    check(is(lg::view_why(true, 2, 2, false, false, false), "view_closed"),
          "4-slot host with 2 clients: view 2 closed");
    check(is(lg::view_why(true, 1, 3, false, false, false), "no_snap"), "client slot not yet heard");
    check(lg::view_why(true, 1, 3, true, false, false) == nullptr, "live client keeps its bodies");
    check(is(lg::view_why(true, 1, 3, true, true, false), "left"), "silent client past peerleft: bodies removed");
    check(is(lg::view_why(true, 1, 3, true, true, true), "bye"), "client sent BYE");
    check(lg::view_why(true, 0, 3, true, false, false) == nullptr, "view 0 alive in multi");

    bool sp[4] = {false, false, false, false};
    check(lg::spawn_turn(0, sp, 4), "nobody spawning: view 0 may spawn");
    sp[1] = true;
    check(!lg::spawn_turn(0, sp, 4) && !lg::spawn_turn(2, sp, 4), "view 1 spawning: views 0 and 2 wait");
    check(lg::spawn_turn(1, sp, 4), "the spawning view continues its own spawn");
    sp[1] = false;
    sp[3] = true;
    check(!lg::spawn_turn(1, sp, 4) && lg::spawn_turn(3, sp, 4), "one spawn at a time across 4 views");

    {
        lg::Hold h;
        lg::hold_arm(h, true, 0.0);
        // Low queue while stable -> starts same_at at t=1.
        lg::hold_step(h, true, true, 2, 1.0, 60.0, 8.0);
        check(h.held && h.same_at.has_value() && *h.same_at == 1.0, "hold_step starts same_at on low count");
        // Unstable tick -> must reset same_at!
        lg::hold_step(h, true, false, 2, 5.0, 60.0, 8.0);
        check(h.held && !h.same_at.has_value(), "hold_step resets same_at when !stable");
        // Stable again at t=20 -> must NOT release immediately using stale t=1!
        lg::hold_step(h, true, true, 2, 20.0, 60.0, 8.0);
        check(h.held && h.same_at.has_value() && *h.same_at == 20.0,
              "hold_step restarts same_at cleanly after !stable");
        // After stall elapsed (t=28) -> releases cleanly.
        std::string msg = lg::hold_step(h, true, true, 2, 28.0, 60.0, 8.0);
        check(!h.held && msg.find("qholdstall") != std::string::npos, "hold_step releases after stall duration");
    }

    // pid-keyed farLookByPid LRU cache (cap 16, 3-4P disconnect stability, single-pid redress invalidation)
    {
        namespace tplg = m01::tplg;
        tplg::FarLookLru<std::string> cache;
        for (int pid = 1; pid <= 16; ++pid)
            cache.put(pid, "mesh_" + std::to_string(pid));
        check(cache.size() == tplg::kFarLookCap, "farLookByPid fills to cap 16");
        // Touch pid 1 so pid 2 becomes LRU
        check(cache.find(1) && *cache.find(1) == "mesh_1", "farLookByPid find returns entry and refreshes LRU");
        cache.put(17, "mesh_17");
        check(cache.size() == tplg::kFarLookCap && cache.peek(1) != nullptr && cache.peek(2) == nullptr &&
                  cache.peek(17) != nullptr,
              "farLookByPid evicts LRU pid (2) while keeping touched pid (1) and new pid (17)");
        // Single-pid redress invalidation leaves all other peers untouched (3-4P isolation)
        check(cache.erase(3) && cache.peek(3) == nullptr && cache.peek(4) != nullptr && *cache.peek(4) == "mesh_4",
              "farLookByPid single-pid invalidation preserves other peers' cached looks");
    }

    // Bounded post-teleport cleanup (G.gone settle-wait + deadline ceiling, G.late cap 8, proto SID vs MaxHP, cine
    // gate)
    {
        namespace tplg = m01::tplg;
        check(tplg::tpdrop_allowed(true, false, true), "tpdrop allowed on host when host cine off");
        check(!tplg::tpdrop_allowed(true, true, false), "tpdrop gated on host when host cine on");
        check(tplg::tpdrop_allowed(false, true, false), "tpdrop allowed on client when remote cine off");
        check(!tplg::tpdrop_allowed(false, false, true), "tpdrop gated on client when remote cine on");

        // Candidate matching: SID takes precedence over MaxHP (modded high-HP boss with readable SID is never killed)
        check(tplg::tpkill_match(false, false, false, true, "Nola_RemotePlayer", false, 0.0),
              "tpkill matches Nola_RemotePlayer by prototype SID");
        check(tplg::tpkill_match(false, false, false, true, "Nola_RemoteTarget", false, 0.0),
              "tpkill matches Nola_RemoteTarget by prototype SID");
        check(!tplg::tpkill_match(false, false, false, true, "ModBoss_Strelok", true, 5000.0),
              "tpkill rejects modded 5000-HP NPC when readable SID is non-NOLA");
        check(!tplg::tpkill_match(false, false, false, true, "ModBoss_Tank", true, 100000.0),
              "tpkill rejects modded 100000-HP NPC when readable SID is non-NOLA");
        check(tplg::tpkill_match(false, false, false, false, "", true, 100000.0),
              "tpkill falls back to MaxHP 100000 only when SID unavailable");
        check(tplg::tpkill_match(false, false, false, false, "", true, 5000.0),
              "tpkill falls back to MaxHP 5000 only when SID unavailable");
        check(!tplg::tpkill_match(false, false, false, false, "", true, 250.0),
              "tpkill fallback rejects normal NPC MaxHP");
        check(!tplg::tpkill_match(true, false, false, true, "Nola_RemotePlayer", true, 100000.0),
              "tpkill skips active body across all views");
        check(!tplg::tpkill_match(false, true, false, true, "Nola_RemotePlayer", true, 100000.0),
              "tpkill skips natOwn actor");
        check(!tplg::tpkill_match(false, false, true, true, "Nola_RemotePlayer", true, 100000.0),
              "tpkill skips storyNpc actor");

        // G.gone settle-wait releases early when destroyed addrs vanish, or at bodywait + 2s ceiling
        tplg::TpKillState st;
        st.on_teleport(100.0, 5.0, {0x1001, 0x1002});
        check(st.gone_busy(101.0, {0x1001}), "G.gone stays busy while tracked destroyed actor still exists");
        check(!st.gone_busy(102.0, {}), "G.gone releases early once all tracked actors vanish");

        st.on_teleport(200.0, 5.0, {0x2001});
        check(st.gone_busy(206.9, {0x2001}), "G.gone stays busy before bodywait + 2s ceiling");
        check(!st.gone_busy(207.0, {0x2001}), "G.gone releases at bodywait + 2s ceiling even if GC delayed");

        // G.late throttled at 0.5 s and capped at 8 kills per teleport
        check(st.should_scan_late(200.0), "G.late runs immediate first scan");
        check(!st.should_scan_late(200.3), "G.late throttles scans within 0.5s");
        check(st.should_scan_late(200.5), "G.late permits scan after 0.5s");
        for (int i = 0; i < tplg::TpKillState::kLateCap; ++i)
        {
            check(st.can_kill_late(), "G.late permits up to 8 kills");
            st.note_late_kill();
        }
        check(!st.can_kill_late() && !st.should_scan_late(201.5), "G.late stops after 8-kill cap");
    }

    std::printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
