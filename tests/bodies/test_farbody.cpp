// Far-body logic: mesh choice, capture retry, loop rate and the far to near hand-off.
#include "s2m_bodies_logic.h"

#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace lg = m01::lg;

static std::map<std::string, double> g_fl;
static double FL(const char *k, double d)
{
    auto it = g_fl.find(k);
    return it == g_fl.end() ? d : it->second;
}
static std::string FS(const char *)
{
    return "nil";
}
static void LOG(const std::string &)
{
}
static const lg::Ctx C{&FL, &FS, &LOG};

static int fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
}

struct Mesh
{
    std::string path;
    bool main = false;
    bool vis = true;
};

static bool has_path(const std::vector<Mesh> &v, const char *p)
{
    for (const Mesh &m : v)
        if (m.path == p)
            return true;
    return false;
}

static void test_trim()
{
    // A hidden dummy head (priority 1) must not push a visible suit part (priority 3) out of the cap.
    std::vector<Mesh> list = {
        {"/G/SK_dummy_head", false, false}, {"/G/SK_body", true, true},    {"/G/SK_suit_a", false, true},
        {"/G/SK_suit_b", false, true},      {"/G/SK_suit_c", false, true},
    };
    lg::far_trim(list);
    check(list.size() == 3, "trim: capped at three meshes");
    check(!has_path(list, "/G/SK_dummy_head"), "trim: the hidden head is gone");
    check(has_path(list, "/G/SK_body") && has_path(list, "/G/SK_suit_a") && has_path(list, "/G/SK_suit_b"),
          "trim: main body and the first visible parts stay");
    check(list[0].main, "trim: the main mesh stays first so it leads the pose");

    // Visible head and helmet keep their priority order over plain parts.
    std::vector<Mesh> pri = {
        {"/G/SK_suit_a", false, true}, {"/G/SK_helmet_x", false, true}, {"/G/SK_head_x", false, true},
        {"/G/SK_body", true, true},    {"/G/SK_suit_b", false, true},
    };
    lg::far_trim(pri);
    check(pri.size() == 3 && pri[0].main && pri[1].path == "/G/SK_head_x" && pri[2].path == "/G/SK_helmet_x",
          "trim: main, then head, then helmet");

    std::vector<Mesh> none = {{"/G/SK_dummy_head", false, false}, {"/G/SK_body", true, false}};
    lg::far_trim(none);
    check(none.empty(), "trim: nothing visible leaves an empty list");
}

static void test_capture_retry()
{
    check(lg::far_cap_backoff(1) == 1.0 && lg::far_cap_backoff(2) == 2.0 && lg::far_cap_backoff(3) == 4.0 &&
              lg::far_cap_backoff(4) == 8.0 && lg::far_cap_backoff(40) == 8.0,
          "capture retry: wait doubles then caps at 8 s");
    check(lg::far_cap_next(0, 10.0, 0.0) == lg::FarCap::capture, "capture retry: first attempt is immediate");
    check(lg::far_cap_next(1, 10.5, 11.0) == lg::FarCap::wait, "capture retry: waits out the backoff");
    check(lg::far_cap_next(1, 11.0, 11.0) == lg::FarCap::capture, "capture retry: tries again when the wait ends");
    check(lg::far_cap_next(lg::kFarCapMaxFails, 99.0, 0.0) == lg::FarCap::giveup,
          "capture retry: gives up after the budget");

    // A capture that never succeeds: bounded attempts, then the near puppet is released.
    int misses = 0, attempts = 0, waits = 0;
    double retryAt = 0;
    bool gaveUp = false;
    for (double now = 0; now < 120 && !gaveUp; now += 0.1)
    {
        switch (lg::far_cap_next(misses, now, retryAt))
        {
        case lg::FarCap::capture:
            attempts++;
            misses++;
            retryAt = now + lg::far_cap_backoff(misses);
            break;
        case lg::FarCap::wait:
            waits++;
            break;
        case lg::FarCap::giveup:
            gaveUp = true;
            break;
        }
    }
    check(gaveUp && attempts == lg::kFarCapMaxFails && waits > 0,
          "capture retry: a capture that never works is tried a bounded number of times");
}

static void test_rate()
{
    check(lg::far_rate(C, "idle", 0.0) == 1.0, "rate: idle plays at 1.0");
    check(std::fabs(lg::far_rate(C, "run", 388.0) - 388.0 / 285.0) < 1e-9, "rate: run clip follows ground speed");
    check(lg::far_rate(C, "run", 861.0) == 2.5, "rate: sprint speed is capped");
    check(lg::far_rate(C, "walk", 40.0) == 0.6, "rate: slow walk is floored");
    check(std::fabs(lg::far_rate(C, "walk", 114.0) - 1.0) < 1e-9, "rate: walk at its natural speed plays at 1.0");
    check(lg::far_rate(C, "crouch", 300.0) == 1.0, "rate: a state with no natural speed plays at 1.0");
    g_fl["pamaxr"] = 1.5;
    check(lg::far_rate(C, "run", 861.0) == 1.5, "rate: the cap follows the flag");
    g_fl.clear();
}

static void test_handoff()
{
    using H = lg::FarHand;
    check(lg::far_handoff_step(true, false, false, 10.1, 10.0, 3.0) == H::keep,
          "handoff: the far body stays while the puppet is not placed");
    check(lg::far_handoff_step(true, true, false, 10.4, 10.0, 3.0) == H::done,
          "handoff: the far body is released when the puppet is placed");
    check(lg::far_handoff_step(true, false, false, 13.0, 10.0, 3.0) == H::abort, "handoff: a stuck spawn times out");
    check(lg::far_handoff_step(false, false, false, 10.1, 10.0, 3.0) == H::abort,
          "handoff: a destroyed far body ends it");
    check(lg::far_handoff_step(true, true, true, 10.1, 10.0, 3.0) == H::abort,
          "handoff: an away remote (dead, cutscene, stale) ends it even with a puppet");

    // The typical spawn gap of 0.3 to 0.7 s: the far body is shown for every tick of it.
    int shown = 0;
    bool released = false;
    const double ready = 0.4;
    for (double now = 0; now < 2.0 && !released; now += 0.033)
    {
        switch (lg::far_handoff_step(true, now >= ready, false, now, 0.0, 3.0))
        {
        case H::keep:
            shown++;
            break;
        default:
            released = true;
        }
    }
    check(released && shown >= 11, "handoff: no empty frames across the spawn gap");
}

static void test_playout_delay()
{
    lg::Mover K;
    K.T = 0.1;
    K.av = true;
    K.jit = 0.05;
    K.off = 0.0;
    check(std::fabs(lg::mover_playout_delay_s(C, K) - 0.2) < 1e-9, "playout: interval + pad + jitter");
    check(lg::anim_playout_delay_s(C, K) == 0.0, "playout: a non-interpolating mover has no animation delay");
    g_fl["nsip"] = 1;
    check(std::fabs(lg::anim_playout_delay_s(C, K) - 0.2) < 1e-9,
          "playout: an interpolating mover delays the animation");
    K.jit = 5.0;
    check(std::fabs(lg::mover_playout_delay_s(C, K) - 0.3) < 1e-9, "playout: jitter is capped");
    lg::Mover fresh;
    check(lg::anim_playout_delay_s(C, fresh) == 0.0, "playout: no clock offset yet means no delay");
    g_fl.clear();
}

int main()
{
    test_trim();
    test_capture_retry();
    test_rate();
    test_handoff();
    test_playout_delay();
    std::printf("farbody: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
