#include "s2m_bodies_logic.h"

#include <cstdio>
#include <string>

namespace lg = m01::lg;

static int fails = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++fails;
}

int main()
{
    lg::Hold h;
    lg::hold_arm(h, true, 100);
    check(h.held && h.at && *h.at == 100, "armed");
    check(lg::hold_step(h, true, false, 531, 102, 300).empty() && h.held, "not stable: no read");
    std::string m = lg::hold_step(h, true, true, 531, 105, 300);
    check(h.held && m.find("nodes=531") != std::string::npos, "held logs once");
    check(lg::hold_step(h, true, true, 531, 150, 300).empty() && h.held, "held quiet");
    m = lg::hold_step(h, true, true, 0, 221.2, 300);
    check(!h.held && m.find("why=empty nodes=0 wait_s=121.2") != std::string::npos, "released at 0 after 121 s");
    check(lg::hold_step(h, true, true, 531, 230, 300).empty() && !h.held, "no re-latch without a new pawn");
    lg::hold_arm(h, true, 1000);
    lg::hold_step(h, true, true, 7, 1005, 300);
    m = lg::hold_step(h, true, true, 7, 1301, 300);
    check(!h.held && m.find("qholdmax") != std::string::npos, "cap releases");
    lg::hold_arm(h, true, 2000);
    m = lg::hold_step(h, true, true, -1, 2005, 300);
    check(!h.held, "no ScenarioManager releases");
    lg::hold_arm(h, true, 3000);
    check(lg::hold_step(h, false, true, 531, 3005, 300).empty() && !h.held, "qhold 0 never holds");
    lg::hold_arm(h, false, 4000);
    check(!h.held, "arm off");
    lg::hold_arm(h, true, 5000);
    check(lg::hold_step(h, true, true, 50, 5005, 300, 8).find("nodes=50") != std::string::npos && h.held,
          "high q holds");
    check(lg::hold_step(h, true, true, 1, 5010, 300, 8).empty() && h.held, "low q starts stall timer");
    check(lg::hold_step(h, true, true, 2, 5014, 300, 8).empty() && h.held,
          "low q bounce within 1..5 does not reset stall timer");
    m = lg::hold_step(h, true, true, 1, 5018, 300, 8);
    check(!h.held && m.find("qholdstall") != std::string::npos, "stalled low q releases early despite 1..5 bounce");
    std::printf("hold: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
