#include "s2m_bodies_logic.h"
#include "s2m_pcompass_logic.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c, msg)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL %s\n", msg);                                                                             \
            g_fail++;                                                                                                  \
        }                                                                                                              \
    } while (0)

static int32_t uid(int view, int parity)
{
    return pcomp::mark_uid(static_cast<int32_t>(pcomp::kUidBase), view, parity);
}

static int view_at(int32_t u)
{
    return pcomp::mark_view_of(u, static_cast<int32_t>(pcomp::kUidBase), pcomp::kViews);
}

static int parity_at(int32_t u)
{
    return pcomp::mark_parity_of(u, static_cast<int32_t>(pcomp::kUidBase), pcomp::kViews);
}

static bool mark_at(int32_t u)
{
    return pcomp::mark_synthetic(u, static_cast<int32_t>(pcomp::kUidBase), pcomp::kViews);
}

int main()
{
    // Every view owns two adjacent UIDs, so a rebucket can remove the old marker and add the new one in
    // the same frame without the compass HUD aliasing both onto the widget it is still tearing down.
    for (int v = 0; v < pcomp::kViews; ++v)
    {
        int32_t p0 = uid(v, 0), p1 = uid(v, 1);
        CHECK(p1 == p0 + 1, "the two parities of a view are adjacent");
        CHECK(p0 != p1, "a recreate flips to a different uid");
        CHECK(view_at(p0) == v && view_at(p1) == v, "both parities map back to their view");
        CHECK(parity_at(p0) == 0 && parity_at(p1) == 1, "parity round-trips through the uid");
        CHECK(mark_at(p0) && mark_at(p1), "both parities classify as marker uids");
    }

    // Cross-view collisions would make one peer's marker answer for another peer's view.
    for (int a = 0; a < pcomp::kViews; ++a)
        for (int b = 0; b < pcomp::kViews; ++b)
            for (int pa = 0; pa < pcomp::kMarkParities; ++pa)
                for (int pb = 0; pb < pcomp::kMarkParities; ++pb)
                    if (a != b || pa != pb)
                        CHECK(uid(a, pa) != uid(b, pb), "distinct view/parity pairs never share a uid");

    // The legacy single-uid classifier only covers the first two views of the widened range; cleanup
    // paths therefore have to use the parity-aware classifier or they orphan the rotated markers.
    CHECK(pcomp::synthetic(uid(0, 0)) && pcomp::synthetic(uid(0, 1)), "legacy range still matches low views");
    CHECK(!pcomp::synthetic(uid(2, 0)) || !pcomp::synthetic(uid(3, 1)), "legacy range does not cover every parity");
    CHECK(mark_at(uid(2, 0)) && mark_at(uid(3, 1)), "parity-aware range covers the high views");

    // Anything outside the two-parity window is a world marker and must never be reclassified.
    CHECK(!mark_at(static_cast<int32_t>(pcomp::kUidBase) - 1), "uid below the range is not a marker");
    CHECK(!mark_at(uid(pcomp::kViews - 1, 1) + 1), "uid above the range is not a marker");
    CHECK(!mark_at(static_cast<int32_t>(pcomp::kDeadUidBase)), "dead markers are a separate range");

    // Rebucket sequence: delete the live uid, flip parity, add the new one. Each step must produce a uid
    // the HUD has never seen in that same tick, and the alternation must stay deterministic.
    uint8_t parity = 0;
    int32_t live = uid(0, parity);
    for (int i = 0; i < 33; ++i)
    {
        int32_t removed = live;
        parity = static_cast<uint8_t>(pcomp::mark_parity_next(parity));
        live = uid(0, parity);
        CHECK(live != removed, "recreated marker never reuses the removed uid");
        CHECK(view_at(live) == 0, "recreated marker stays bound to its view");
        CHECK(parity_at(live) == parity, "recreated marker reports the flipped parity");
        CHECK(parity == (i % 2 == 0 ? 1 : 0), "parity alternates on every recreate");
    }

    if (g_fail)
        std::printf("pcmark: FAIL (%d)\n", g_fail);
    else
        std::printf("pcmark: PASS\n");
    return g_fail ? 1 : 0;
}
