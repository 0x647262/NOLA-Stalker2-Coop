// Generator look of a spawned copy: what is left undone is a counted miss that keeps the look open.
#include <cstdio>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>
#include "../../src/s2n_look.h"
#include "../../src/s2n_look_logic.h"

using namespace s2nlg;

static int g_fail = 0, g_ok = 0;
#define CHECK(c, ...)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (c)                                                                                                         \
            ++g_ok;                                                                                                    \
        else                                                                                                           \
        {                                                                                                              \
            ++g_fail;                                                                                                  \
            std::printf("FAIL %s:%d ", __FILE__, __LINE__);                                                            \
            std::printf(__VA_ARGS__);                                                                                  \
            std::printf("\n");                                                                                         \
        }                                                                                                              \
    } while (0)

// A copy dressed from a host look the way apply_look does it, over a fake generator that knows `known`
// pick names: the engine rebuilds the picks it knows and the copy keeps its default for the rest.
struct Fake
{
    std::set<std::string> known;
    std::string cur = "Ful_sta_22/Fac_30_04";
    bool hasObj = true;
    bool on = true;
    Miss apply_why = Miss::none;
    int apply(const std::string &g)
    {
        apply_why = Miss::none;
        if (!on)
        {
            apply_why = Miss::gen_off;
            return -1;
        }
        if (g.find('/') == std::string::npos)
        {
            apply_why = Miss::bad_look;
            return -1;
        }
        if (!hasObj)
        {
            apply_why = Miss::no_gen_obj;
            return -1;
        }
        const int r = s2nlook::gen_apply_plan(
            g, cur, [] {},
            [&](const std::string &, const std::string &want) {
                size_t i = 0;
                while (i <= want.size())
                {
                    size_t j = want.find('/', i);
                    if (j == std::string::npos)
                        j = want.size();
                    if (!known.count(want.substr(i, j - i)))
                        return false;
                    i = j + 1;
                }
                cur = want;
                return true;
            });
        if (r < 0)
            apply_why = Miss::redress_failed;
        return r;
    }
};

// One pass over a host generator look "<gen>/<picks>"; returns the outcome the caller sees.
struct Pass
{
    Miss miss;
    int mism;
    bool natg;
};
static Pass pass(Fake &f, const std::string &host_gen, const Make &mk, int look_diff_mism = 0)
{
    const bool natg = !host_gen.empty() && f.apply(host_gen) >= 0;
    const std::string want = host_gen.substr(host_gen.find('/') == std::string::npos ? 0 : host_gen.find('/') + 1);
    const bool same = natg && f.cur == want;
    const Miss m = classify(!host_gen.empty(), natg, f.apply_why, same, mk);
    return {m, look_diff_mism + mism_add(m), natg};
}

static void t_unknown_suit_is_applied()
{
    // A Ward generator the old suit tables never listed: the host's picks are applied as sent.
    Fake f;
    f.known = {"Ful_war_01", "Fac_30_08", "Hea_war_03_b"};
    Pass p = pass(f, "WAR_03_a_MeshGenerator/Ful_war_01/Fac_30_08/Hea_war_03_b", Make{});
    CHECK(p.natg && p.miss == Miss::none && p.mism == 0, "a known set of picks leaves the copy on the host look");
    CHECK(f.cur == "Ful_war_01/Fac_30_08/Hea_war_03_b", "picks verbatim: %s", f.cur.c_str());
}

static void t_unreproduced_look_is_a_miss()
{
    // The copy cannot take the generator look: that is a counted miss, not a quiet "done".
    {
        Fake f;
        f.hasObj = false;
        Pass p = pass(f, "WAR_01_a_MeshGenerator/Ful_war_01", Make{});
        CHECK(!p.natg && p.miss == Miss::no_gen_obj && p.mism == 1, "no generator object keeps the look open");
    }
    {
        Fake f;
        f.on = false;
        Pass p = pass(f, "WAR_01_a_MeshGenerator/Ful_war_01", Make{});
        CHECK(p.miss == Miss::gen_off && p.mism == 1, "generator redress off is a miss");
    }
    {
        Fake f; // knows no pick of the host's
        Pass p = pass(f, "WAR_01_a_MeshGenerator/Ful_war_01/Fac_30_08", Make{});
        CHECK(p.miss == Miss::redress_failed && p.mism == 1, "picks the copy cannot build are a failure");
    }
    {
        Fake f;
        Pass p = pass(f, "", Make{});
        CHECK(p.miss == Miss::none && p.mism == 0, "a host look without a generator has nothing to reproduce");
    }
}

static void t_retry_when_data_arrives()
{
    // First pass: no generator object yet. The look stays open; once the object exists it is applied.
    Fake f;
    f.known = {"Ful_war_01", "Fac_30_08"};
    f.hasObj = false;
    const std::string g = "WAR_01_a_MeshGenerator/Ful_war_01/Fac_30_08";
    Pass a = pass(f, g, Make{});
    CHECK(a.mism > 0, "pass 1 is a mismatch, so the caller applies it again");
    f.hasObj = true;
    Pass b = pass(f, g, Make{});
    CHECK(b.miss == Miss::none && b.mism == 0 && f.cur == "Ful_war_01/Fac_30_08",
          "pass 2 puts the host look on the copy and closes it");
}

static void t_unmade_parts_are_failures()
{
    Make mk;
    mk.need = 8;
    mk.made = 6;
    mk.capped = 2;
    CHECK(mk.unmade() == 2 && mk.need == mk.made + mk.unmade(), "need = made + unmade");
    Make face;
    face.need = 1;
    face.own_face = 1;
    CHECK(face.unmade() == 1, "a part skipped for the copy's own face is unmade");

    Fake f;
    f.known = {"Ful_war_01"};
    Pass p = pass(f, "WAR_01_a_MeshGenerator/Ful_war_01", mk, 2);
    CHECK(p.miss == Miss::unmade, "a look with unmade parts is reported");
    CHECK(p.mism == 2, "unmade parts are not counted twice (the part comparison has them)");

    // Where the make loop stops, and which counter the rest goes to.
    CHECK(make_stop(12, 12, true) == Stop::capped, "per-pass cap");
    CHECK(make_stop(3, 12, false) == Stop::noroom, "component limit");
    CHECK(make_stop(3, 12, true) == Stop::go, "room left");
    CHECK(make_stop(12, 12, false) == Stop::capped, "cap wins over room");
}

static void t_host_part_counting()
{
    // gen_host used to count parts made on an earlier pass again, which put it above gen_made with
    // no failure anywhere. Reused parts are now their own kind.
    CHECK(host_part_need(false, 0, true, true, true) == Need::native, "native match");
    CHECK(host_part_need(false, 1, true, true, true) == Need::reuse, "made on an earlier pass");
    CHECK(host_part_need(false, -1, true, true, true) == Need::make, "unmatched visible part is made");
    CHECK(host_part_need(false, -1, true, true, false) == Need::lost, "unmatched and not made is lost");
    CHECK(host_part_need(false, -1, false, true, true) == Need::drop, "hidden part needs nothing");
    CHECK(host_part_need(true, -1, true, true, true) == Need::keep, "props and the body root are left alone");

    int gen_host = 0, reuse = 0, made = 0;
    const int firsts[] = {0, 1, 1, -1, -1};
    for (int first : firsts)
    {
        const Need n = host_part_need(false, first, true, true, true);
        if (n == Need::make)
        {
            ++gen_host;
            ++made;
        }
        else if (n == Need::reuse)
            ++reuse;
    }
    CHECK(gen_host == made && reuse == 2, "gen_made no longer falls short of gen_host without a failure");
}

static void t_miss_log_once()
{
    std::string last;
    CHECK(miss_is_new(last, Miss::no_gen_obj), "the first miss is logged");
    CHECK(!miss_is_new(last, Miss::no_gen_obj), "the same miss is not logged again");
    CHECK(miss_is_new(last, Miss::redress_failed), "a changed reason is logged");
    CHECK(!miss_is_new(last, Miss::none) && last.empty(), "a good pass clears it");
    CHECK(miss_is_new(last, Miss::redress_failed), "and the next miss is logged again");
}

static void t_retry_budget()
{
    // A pick the copy's table does not know fails every pass: three retries, then it stops for good.
    MissBudget b;
    bool first = false;
    const std::string g = "WAR_01_a_MeshGenerator/Ful_war_01/Fac_unknown";
    int open = 0;
    for (int i = 0; i < kMissRetryMax; ++i)
        open += miss_open(b, g, Miss::redress_failed, first) ? 1 : 0;
    CHECK(open == kMissRetryMax && !first, "the first passes keep the look open");
    CHECK(!miss_open(b, g, Miss::redress_failed, first) && first, "the next pass gives up, once");
    CHECK(!miss_open(b, g, Miss::redress_failed, first) && !first, "and stays given up without a repeat report");
    CHECK(b.gave_up, "the copy is marked as given up");

    // A different host look starts over; a good pass clears the budget.
    CHECK(miss_open(b, "WAR_01_a_MeshGenerator/Ful_war_02/Fac_30_08", Miss::redress_failed, first) && !b.gave_up,
          "a new host look gets a new budget");
    CHECK(miss_open(b, g, Miss::none, first) && b.n == 0, "a good pass clears the count");

    // Only a redress that keeps failing is given up on. A generator object that has not appeared yet,
    // picks that may still take, and unmade parts keep the look open.
    for (Miss m : {Miss::no_gen_obj, Miss::picks_differ, Miss::unmade, Miss::gen_off})
    {
        MissBudget u;
        bool all_open = true;
        for (int i = 0; i < 4 * kMissRetryMax; ++i)
            all_open = miss_open(u, g, m, first) && all_open && !first;
        CHECK(all_open && !u.gave_up, "%s never gives up", miss_name(m));
    }
    // Waiting for the generator object does not eat into the redress budget.
    MissBudget w;
    for (int i = 0; i < 2 * kMissRetryMax; ++i)
        miss_open(w, g, Miss::no_gen_obj, first);
    CHECK(miss_open(w, g, Miss::redress_failed, first) && w.n == 1, "no_gen_obj passes leave the budget alone");

    // A released copy goes back to the pool: its entry is dropped and the next copy at that address
    // starts fresh.
    MissBook book;
    for (int i = 0; i <= kMissRetryMax; ++i)
        book.open(0x1000, g, Miss::redress_failed, first);
    CHECK(book.gave_up(0x1000, g), "the first copy gave up");
    book.forget(0x1000);
    CHECK(!book.gave_up(0x1000, g) && book.open(0x1000, g, Miss::redress_failed, first),
          "a reused address starts with a fresh budget");
    CHECK(!book.gave_up(0x1000, g), "and it is not given up after one miss");
}

int main()
{
    t_retry_budget();
    t_unknown_suit_is_applied();
    t_unreproduced_look_is_a_miss();
    t_retry_when_data_arrives();
    t_unmade_parts_are_failures();
    t_host_part_counting();
    t_miss_log_once();
    std::printf("lookgen: %d ok, %d fail\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
