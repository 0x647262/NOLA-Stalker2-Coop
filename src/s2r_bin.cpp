#include "s2r_bin.h"

#include <cstdio>

namespace s2r::bin
{

static_assert(kTypeNpcB == 14, "T_NPCB must be 14");
static_assert(kTypeStr == 15, "T_STR must be 15");
static_assert(kMtuSafe == 1150, "MTU safe cap must be 1150 B");
static_assert(kTier0MaxCm == 4000.0 && kTier1MaxCm == 8000.0 && kTier2MaxCm == 12000.0,
              "Distance tier boundaries must be 40 m / 80 m / 120 m");

std::string format_bin_stats(const RecipientEncoder::Stats &es, const LaneScheduler::Stats &ls, size_t str_count)
{
    char b[320];
    std::snprintf(
        b, sizeof b,
        "key=%llu delta=%llu skip=%llu sleep_skip=%llu settled_skip=%llu wake=%llu despawn=%llu str=%zu "
        "p0=%llu/%lluB p1=%llu/%lluB p2=%llu/%lluB p2_save=%llu",
        (unsigned long long)es.npcs_key, (unsigned long long)es.npcs_delta, (unsigned long long)es.npcs_skipped,
        (unsigned long long)es.npcs_sleep_skip, (unsigned long long)es.npcs_settled_skip, (unsigned long long)es.wakes,
        (unsigned long long)es.despawns, str_count, (unsigned long long)ls.p0_tx, (unsigned long long)ls.p0_bytes,
        (unsigned long long)ls.p1_tx, (unsigned long long)ls.p1_bytes, (unsigned long long)ls.p2_tx,
        (unsigned long long)ls.p2_bytes, (unsigned long long)ls.p2_starve_saves);
    return b;
}

} // namespace s2r::bin
