#include "../../src/s2n_l1_logic.h"
#include "../../src/s2n_root_logic.h"

#include <cstdio>
#include <map>

static int fails = 0;
#define CHECK(c, m)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL %d: %s\n", __LINE__, m);                                                                 \
            ++fails;                                                                                                   \
        }                                                                                                              \
    } while (0)

int main()
{
    s2n_l1::RelMap r;
    // Released dead copy: skipped while it is dead and has the same identity.
    r.release(0x1000, 2899, 7, 10.0, "BP_AI_Bloodsucker_C_1", 1);
    CHECK(r.skip(0x1000, 2899, 7, 10.5, false), "released dead body stays out of the index");
    // A live object at the same address (new incarnation) is adopted.
    CHECK(!r.skip(0x1000, 2899, 7, 11.0, true), "live replacement at a reused address is not skipped");
    CHECK(r.size() == 0, "tombstone removed when the address holds a live body");
    // UID or generation mismatch is stale.
    r.release(0x2000, 2900, 7, 20.0, "BP_AI_Flesh_C_1", 1);
    CHECK(!r.skip(0x2000, 2901, 7, 20.5, false), "different host uid drops the tombstone");
    r.release(0x3000, 2902, 7, 30.0, "BP_AI_Flesh_C_1", 1);
    CHECK(!r.skip(0x3000, 2902, 8, 30.5, false), "different local generation drops the tombstone");
    // Bounded leak: an address that never appears again is pruned.
    r.release(0x4000, 2903, 7, 40.0, "BP_AI_Flesh_C_1", 1);
    CHECK(r.size() == 1, "one tombstone");
    r.prune(100.0, 30.0);
    CHECK(r.size() == 0, "tombstone not seen for 30 s is pruned");
    // Repeated revives with address reuse do not leak.
    for (int i = 0; i < 1000; ++i)
        r.release(0x5000 + (uintptr_t)(i % 8), 3000 + i, 7, 200.0 + i, "BP_AI_Flesh_C_1", 1);
    r.prune(1300.0, 30.0);
    CHECK(r.size() == 0, "repeated release/re-adopt leaves no unbounded tombstone set");
    // Root ownership: only an object whose flag this layer raised is lowered again.
    {
        std::map<int, bool> flag{{1, false}, {2, true}, {3, false}};
        s2n_root::Ledger<int> led;
        int made = 0;
        for (int id : {1, 2, 3})
            if (led.acquire(flag[id], [&] {
                    ++made;
                    return id;
                }))
                flag[id] = true;
        CHECK(led.size() == 2 && made == 2, "an object that was already root-set is never recorded");
        led.acquire(flag[1], [&] {
            ++made;
            return 1;
        });
        CHECK(led.size() == 2 && made == 2, "re-acquiring an owned object does not record it twice");
        led.release([&](int id) { flag[id] = false; });
        CHECK(!flag[1] && !flag[3], "owned objects are unrooted on release");
        CHECK(flag[2], "an object rooted by someone else keeps its root after release");
        CHECK(led.size() == 0, "release forgets every owned object");
        int lowered = 0;
        led.release([&](int) { ++lowered; });
        CHECK(lowered == 0, "a second release has nothing to lower");
    }
    // Roots follow the world epoch: they are released as soon as a later epoch is seen, without a new acquire.
    {
        s2n_root::Ledger<int> led;
        int lowered = 0;
        auto lower = [&](int) { ++lowered; };
        led.sync_epoch(0, lower);
        led.sync_epoch(5, lower);
        led.acquire(false, [] { return 1; });
        led.acquire(false, [] { return 2; });
        led.sync_epoch(5, lower);
        CHECK(lowered == 0 && led.size() == 2, "the same epoch keeps what was rooted");
        led.sync_epoch(0, lower);
        CHECK(lowered == 0 && led.size() == 2, "no world up changes nothing");
        led.sync_epoch(6, lower);
        CHECK(lowered == 2 && led.size() == 0, "a later epoch releases every root of the earlier one");
        led.sync_epoch(6, lower);
        CHECK(lowered == 2, "a second sync at the same epoch lowers nothing more");
        // Epoch moves while nothing is held: the next acquire is judged against the new epoch.
        led.sync_epoch(7, lower);
        led.acquire(false, [] { return 3; });
        led.sync_epoch(7, lower);
        CHECK(lowered == 2 && led.size() == 1, "an object acquired after an idle epoch change is kept");
    }
    return fails ? 1 : 0;
}
