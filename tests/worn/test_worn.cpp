#include "s2m_worn.h"
#define S2M_BODIES_ARMOR_LOGIC_ONLY
#include "s2m_bodies.cpp"
#include <cstdio>

static int fails = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++fails;
}

int main()
{
    using namespace s2m_worn;
    Worn w = parse("2=wpn_m16,4=armor_x,9=bad sid,0=x,17=y,=z,3=");
    check(w.size() == 2 && w[2] == "wpn_m16" && w[4] == "armor_x", "parse keeps slots 1..16 with a valid SID");
    check(str(w) == "2=wpn_m16,4=armor_x", "str round trip");
    check(parse("").empty() && str(Worn{}).empty(), "empty");
    {
        Worn host = parse("1=wpn_knife,2=wpn_m4,4=armor_host");
        Worn mine = parse("1=wpn_knife,2=wpn_ak74,5=helmet_mine");
        Plan p = plan(host, mine);
        check(p.off.size() == 2 && p.off[0] == 2 && p.off[1] == 4, "host M4 and host armour leave the slots");
        check(p.kept.size() == 1 && p.kept[0] == "wpn_knife", "same SID in the same slot stays");
        check(p.on.size() == 2 && p.on[0] == std::make_pair(2, std::string("wpn_ak74")) &&
                  p.on[1] == std::make_pair(5, std::string("helmet_mine")),
              "client weapon and helmet go back on");
    }
    {
        Plan p = plan(parse("2=wpn_m4"), Worn{});
        check(p.off.size() == 1 && p.on.empty() && p.kept.empty(),
              "client wore nothing: host rifle leaves, nothing to wear");
    }
    {
        Plan p = plan(parse("2=wpn_m4"), parse("3=wpn_m4"));
        check(p.off.size() == 1 && p.off[0] == 2 && p.on.size() == 1 && p.on[0].first == 3,
              "same SID in another slot: moved");
    }
    {
        Plan p = plan(parse("2=wpn_ak74"), parse("2=wpn_ak74"));
        check(p.off.empty() && p.on.empty() && p.kept.size() == 1, "identical: nothing changes");
    }

    // T5: Slot 6 suit + Slot 5 helmet resolution, modded/PIR SID matching, deterministic redress & no-op
    {
        std::unordered_map<std::string, std::string> gmap = {
            {"Nasos_Neutral_Armor", "STA_01_a_MeshGenerator"},    {"Newbee_Neutral_Armor", "STA_22_a_MeshGenerator"},
            {"Zorya_Neutral_Armor", "STA_02_a_MeshGenerator"},    {"SEVA_Neutral_Armor", "STA_04_a_MeshGenerator"},
            {"Exoskeleton_Dolg_Armor", "DOL_07_a_MeshGenerator"}, {"Battle_Dolg_Armor", "DOL_01_a_MeshGenerator"},
        };
        std::unordered_set<std::string> known = {"Nasos_Neutral_Armor", "Light_Neutral_Helmet", "Heavy_Duty_Helmet",
                                                 "SEVA_Neutral_Armor"};

        // 1. Live-run combo: slot 5 helmet + slot 6 suit
        auto r1 = s2m_armor::resolve_worn("5=Light_Neutral_Helmet,6=Nasos_Neutral_Armor", gmap);
        check(r1.mapped && r1.suitGen == "STA_01_a_MeshGenerator" && r1.helmetMesh == "Mas_sta_03_d_fac_30_04",
              "armor: slot 5 Light_Neutral_Helmet + slot 6 Nasos_Neutral_Armor resolves both suit & helmet");

        // 2. Unequipping slot 5 helmet while keeping slot 6 suit changes key and triggers redress
        auto r2 = s2m_armor::resolve_worn("6=Nasos_Neutral_Armor", gmap);
        check(r2.mapped && r2.suitGen == "STA_01_a_MeshGenerator" && r2.helmetMesh.empty(),
              "armor: slot 6 suit alone resolves with bare head");
        check(s2m_armor::should_redress(r1.key(), r2.key()),
              "armor: unequipping slot 5 helmet triggers redress even with same slot 6 suit");
        check(!s2m_armor::should_redress(r2.key(), r2.key()), "armor: identical suit+helmet key is no-op");

        // 3. Swapping slot 5 helmet changes key and triggers redress
        auto r3 = s2m_armor::resolve_worn("5=Heavy_Duty_Helmet,6=Nasos_Neutral_Armor", gmap);
        check(r3.mapped && r3.helmetMesh == "Hea_dol_03_a_with_Hea_dol_03_b" &&
                  s2m_armor::should_redress(r1.key(), r3.key()),
              "armor: swapping slot 5 helmet triggers redress");

        // 4. Helmet-only (slot 6 empty) uses default novice jacket + helmet
        auto r4 = s2m_armor::resolve_worn("5=Light_Neutral_Helmet", gmap);
        check(r4.mapped && r4.suitGen == "STA_22_a_MeshGenerator" && r4.helmetMesh == "Mas_sta_03_d_fac_30_04",
              "armor: slot 5 helmet without slot 6 suit falls back to novice jacket + helmet");

        // 5. Naked "-" uses novice jacket + bare head
        auto r5 = s2m_armor::resolve_worn("-", gmap);
        check(r5.mapped && r5.suitGen == "STA_22_a_MeshGenerator" && r5.helmetMesh.empty(),
              "armor: bare '-' resolves to novice jacket + bare head");

        // 6. Closed-helmet suit (SEVA) clears separate slot 5 helmet
        auto r6 = s2m_armor::resolve_worn("5=Light_Neutral_Helmet,6=SEVA_Neutral_Armor", gmap);
        check(r6.mapped && r6.suitGen == "STA_04_a_MeshGenerator" && r6.helmetMesh.empty(),
              "armor: closed-helmet SEVA suit clears separate helmet overlay");

        // 7. PIR / modded SID matching (slot 5/6 accepted unconditionally + substring/faction fallback)
        Worn pirRaw = parse("2=Gun_AK74_ST,5=PIR_GP5_Respirator,6=PIR_Nasos_Neutral_Armor_V2,8=Artifact_Flash");
        Worn pirFilt = s2m_armor::filter_worn_armor(pirRaw, known);
        check(pirFilt.size() == 2 && pirFilt[5] == "PIR_GP5_Respirator" && pirFilt[6] == "PIR_Nasos_Neutral_Armor_V2",
              "armor: filter_worn_armor keeps modded slot 5/6 items and drops weapons/artifacts");
        check(!s2m_armor::is_armor_sid("Blueprint_Heavy_Duty_Helmet_Upgrade_1", known),
              "armor: blueprint/upgrade items rejected by is_armor_sid");
        check(s2m_armor::is_armor_sid("PIR_Sunrise_Suit", known) &&
                  s2m_armor::is_armor_sid("PIR_GP5_Respirator", known),
              "armor: PIR suit/respirator SIDs accepted by is_armor_sid");

        auto rPir1 = s2m_armor::resolve_worn("5=PIR_GP5_Respirator,6=PIR_Nasos_Neutral_Armor_V2", gmap);
        check(rPir1.mapped && rPir1.suitGen == "STA_01_a_MeshGenerator" && rPir1.helmetMesh == "Mas_sta_03_d_fac_30_04",
              "armor: PIR wrapped vanilla SID maps to STA_01_a + default gasmask helmet");

        auto rPir2 = s2m_armor::resolve_worn("5=PIR_Military_Sphere_M20,6=PIR_Sunrise_Suit", gmap);
        check(rPir2.mapped && rPir2.suitGen == "STA_02_a_MeshGenerator" &&
                  rPir2.helmetMesh == "Hea_mil_04_a_fac_30_02_fac_30_04",
              "armor: PIR custom suit+helmet SIDs resolve via faction/tier fallback");

        auto rPir3 = s2m_armor::resolve_worn("6=Exoskeleton_Dolg_Armor_WeightEffect", gmap);
        check(rPir3.mapped && rPir3.suitGen == "DOL_07_a_MeshGenerator",
              "armor: suffixed vanilla suit maps via longest-key substring");

        auto rUnk = s2m_armor::resolve_worn("6=Mod_Custom_Widget_999", gmap);
        check(!rUnk.mapped, "armor: truly unknown non-armor SID without helmet reports unmapped");

        // 8. Deterministic pick canonicalization: different random Host (9) vs Client (8) rolls -> identical output!
        std::vector<std::string> hostRoll = {"Ful_sta_01",
                                             "Fac_30_07",
                                             "Mas_sta_01_a_fac_30_04_fac_30_07_with_Hea",
                                             "Hea_sta_01_b",
                                             "Bpa_sta_01_a_with_Fbe_sta_01_a",
                                             "Fbe_sta_01_a",
                                             "Bbe_sta_01_a",
                                             "Rhi_sta_01_a",
                                             "Lhi_sta_01_b"};
        std::vector<std::string> clientRoll = {"Ful_sta_01",
                                               "Fac_30_16",
                                               "Empty",
                                               "Hea_sta_01_c",
                                               "Bpa_sta_03_h_sta_01_with_Fbe_sta_01_a",
                                               "Rhi_sta_09_d_sta_01",
                                               "Lhi_sta_09_g_sta_01",
                                               "Lhi_sta_09_b_sta_01"};
        auto cHost = s2m_armor::canonicalize_picks("STA_01_a_MeshGenerator", hostRoll, "Mas_sta_03_d_fac_30_04");
        auto cClient = s2m_armor::canonicalize_picks("STA_01_a_MeshGenerator", clientRoll, "Mas_sta_03_d_fac_30_04");
        std::vector<std::string> expectWithHelm = {"Ful_sta_01", "Fac_30_04", "Mas_sta_03_d_fac_30_04"};
        check(cHost == expectWithHelm && cClient == expectWithHelm,
              "armor: Host (9-mesh) and Client (8-mesh) random rolls canonicalize to identical suit+helmet picks");

        auto cBare = s2m_armor::canonicalize_picks("STA_01_a_MeshGenerator", hostRoll, "");
        std::vector<std::string> expectBare = {"Ful_sta_01", "Fac_30_04"};
        check(cBare == expectBare,
              "armor: unequipping helmet strips random NPC masks/hoods to deterministic bare face");

        // Full-head mask helmet (Fac_*) replaces Fac_30_04 rather than stacking two faces
        auto cDutyHelm = s2m_armor::canonicalize_picks("STA_01_a_MeshGenerator", hostRoll, "Fac_30_08_mas_01_a");
        std::vector<std::string> expectDutyHelm = {"Ful_sta_01", "Fac_30_08_mas_01_a"};
        check(cDutyHelm == expectDutyHelm, "armor: full-head Fac_* helmet replaces canonical bare face cleanly");

        // Novice jacket with randomly rolled masked face + gloves -> deterministic bare face + canonical gloves
        std::vector<std::string> noviceMaskedRoll = {
            "Ful_sta_22", "Fac_20_00_mas_01_a_with_Fac_20_00_mas_01_b_with_Hea_sta_09_a_sta_22", "Bpa_svo_01_a_sta_22",
            "Han_01_b"};
        auto cNov = s2m_armor::canonicalize_picks("STA_22_a_MeshGenerator", noviceMaskedRoll, "");
        std::vector<std::string> expectNov = {"Ful_sta_22", "Fac_30_04", "Glo_gen_01_a"};
        check(cNov == expectNov,
              "armor: open-face novice jacket overrides random masked-face roll and canonicalizes gloves");

        // Zorya cloak canonicalized without random hood
        std::vector<std::string> zoryaRoll = {"Ful_sta_02", "Fac_30_02", "Clo_sta_02_a_with_Hea_sta_02_a",
                                              "Glo_gen_01_c"};
        auto cZor = s2m_armor::canonicalize_picks("STA_02_a_MeshGenerator", zoryaRoll, "Mas_sta_03_d_fac_30_04");
        std::vector<std::string> expectZor = {"Ful_sta_02", "Fac_30_04", "Mas_sta_03_d_fac_30_04", "Clo_sta_02_b",
                                              "Glo_gen_01_a"};
        check(cZor == expectZor, "armor: Zorya suit canonicalizes cloak + gloves + helmet deterministically");

        // Closed-helmet SEVA suit keeps canonical integrated visor face
        std::vector<std::string> sevaRoll = {
            "Ful_sta_04", "Fac_30_03_with_Hea_sta_04_a_with_Mas_sta_04_fac_20_00_fac_30_03_with_Bpa_sta_04_a",
            "Bbe_sta_04_a"};
        auto cSeva = s2m_armor::canonicalize_picks("STA_04_a_MeshGenerator", sevaRoll, "");
        std::vector<std::string> expectSeva = {
            "Ful_sta_04", "Fac_20_00_with_Hea_sta_04_a_with_Mas_sta_04_fac_20_00_with_Bpa_sta_04_a"};
        check(cSeva == expectSeva, "armor: closed-helmet SEVA suit canonicalizes visor face across variants");

        // Unique story NPC generator without Ful_* keeps its rolled picks intact
        std::vector<std::string> storyRoll = {"Hea_shram_01_a", "Han_shram_01_a"};
        check(s2m_armor::canonicalize_picks("SHRAM_01_MeshGenerator", storyRoll, "") == storyRoll,
              "armor: unique story NPC generator without Ful_* passes through untouched");
    }

    std::printf("%s\n", fails ? "FAILED" : "ALL PASS");
    return fails ? 1 : 0;
}
