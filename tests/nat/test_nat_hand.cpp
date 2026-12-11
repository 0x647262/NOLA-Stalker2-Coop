#include "../../src/s2n_hand_logic.h"

#include <cstdint>
#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(c, ...)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL %s:%d ", __FILE__, __LINE__);                                                            \
            std::printf(__VA_ARGS__);                                                                                  \
            std::printf("\n");                                                                                         \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)

static void t_canonical()
{
    CHECK(s2nhand::canonical("Glo_sci_01_b") == "Glo_sci_01_a", "scientist gloves map to the canonical pair");
    CHECK(s2nhand::canonical("Han_02_b") == "Glo_sci_01_a", "bare hands map to the scientist pair");
    CHECK(s2nhand::canonical("Glo_tec_01_c") == "Glo_tec_01_a", "technician gloves keep their family");
    CHECK(s2nhand::canonical("Glo_gen_01_g") == "Glo_gen_01_g", "the generic g pick is already canonical");
    // Faction-specific picks are valid SIDs; canonicalization must not erase
    // them, or the generator writes no hand entry and the NPC renders handless.
    CHECK(s2nhand::canonical("Han_sci_01_a") == "Han_sci_01_a", "SIRCAA hands survive");
    CHECK(s2nhand::canonical("Glo_war_01_b") == "Glo_war_01_b", "Ward gloves survive");
    CHECK(s2nhand::canonical("Glo_sir_01_a") == "Glo_sir_01_a", "SIRCAA gloves survive");
    CHECK(s2nhand::canonical("") == "", "an absent pick has no canonical form");
    CHECK(s2nhand::canonical("Ful_sta_01_a") == "", "a non-hand part is not a hand pick");
}

static void t_resolve()
{
    auto onlyCanonical = [](const std::string &s) -> uint32_t { return s == "Glo_sci_01_a" ? 11u : 0u; };
    CHECK(s2nhand::resolve("Glo_sci_01_b", onlyCanonical) == 11u, "canonical SID wins when the table has it");

    auto onlyRolled = [](const std::string &s) -> uint32_t { return s == "Glo_sci_01_b" ? 9u : 0u; };
    CHECK(s2nhand::resolve("Glo_sci_01_b", onlyRolled) == 9u, "rolled pick is the fallback when canonical is absent");

    auto both = [](const std::string &s) -> uint32_t {
        if (s == "Glo_sci_01_a")
            return 5u;
        return s == "Glo_sci_01_b" ? 9u : 0u;
    };
    CHECK(s2nhand::resolve("Glo_sci_01_b", both) == 5u, "canonical is tried before the rolled pick");

    auto none = [](const std::string &) -> uint32_t { return 0u; };
    CHECK(s2nhand::resolve("Han_sci_01_a", none) == 0u, "an unresolvable hand reports zero");
    CHECK(s2nhand::resolve("", none) == 0u, "an absent pick reports zero");

    auto kept = [](const std::string &s) -> uint32_t { return s == "Han_sci_01_a" ? 7u : 0u; };
    CHECK(s2nhand::resolve("Han_sci_01_a", kept) == 7u, "a preserved faction pick resolves directly");
}

int main()
{
    t_canonical();
    t_resolve();
    if (g_fail)
    {
        std::printf("test_nat_hand: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("test_nat_hand: ok\n");
    return 0;
}
