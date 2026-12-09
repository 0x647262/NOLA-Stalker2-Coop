#include "s2m_bodies_logic.h"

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

    std::printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
