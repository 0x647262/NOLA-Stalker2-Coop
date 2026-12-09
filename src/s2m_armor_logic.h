#pragma once

#include "s2m_worn.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace s2m_armor
{
inline constexpr int kSlotHelmet = 5;
inline constexpr int kSlotArmor = 6;
inline constexpr const char *kDefaultSuitGen = "STA_22_a_MeshGenerator";
inline constexpr const char *kCanonicalFace = "Fac_30_04";
inline constexpr const char *kCanonicalGloves = "Glo_gen_01_a";
inline constexpr const char *kDefaultHelmetMesh = "Mas_sta_03_d_fac_30_04";

inline std::string lower_ascii(const std::string &s)
{
    std::string o;
    o.reserve(s.size());
    for (unsigned char c : s)
        o.push_back(static_cast<char>(std::tolower(c)));
    return o;
}

inline bool has_ci(const std::string &lo, const char *sub)
{
    return lo.find(sub) != std::string::npos;
}

inline bool is_armor_sid(const std::string &sid, const std::unordered_set<std::string> &known)
{
    if (sid.empty())
        return false;
    if (known.count(sid))
        return true;
    const std::string lo = lower_ascii(sid);
    static const char *const kDeny[] = {"blueprint", "upgrade", "patch",    "ammo",    "gun",
                                        "wpn",       "nvg",     "detector", "artifact"};
    for (const char *d : kDeny)
        if (has_ci(lo, d))
            return false;
    static const char *const kAllow[] = {"armor",     "helmet", "gasmask",    "mask",     "exoskeleton", "seva",
                                         "spacesuit", "hazmat", "respirator", "headgear", "suit"};
    for (const char *a : kAllow)
        if (has_ci(lo, a))
            return true;
    return false;
}

inline bool is_armor_entry(int slot, const std::string &sid, const std::unordered_set<std::string> &known)
{
    if (!s2m_worn::sidOk(sid))
        return false;
    if (slot == kSlotHelmet || slot == kSlotArmor)
        return true;
    return is_armor_sid(sid, known);
}

inline s2m_worn::Worn filter_worn_armor(const s2m_worn::Worn &raw, const std::unordered_set<std::string> &known)
{
    s2m_worn::Worn filt;
    for (const auto &[slot, sid] : raw)
        if (is_armor_entry(slot, sid, known))
            filt[slot] = sid;
    return filt;
}

inline std::string resolve_suit_gen(const std::string &sid, const std::unordered_map<std::string, std::string> &gmap)
{
    if (sid.empty())
        return {};
    auto exact = gmap.find(sid);
    if (exact != gmap.end())
        return exact->second;

    // Modded/PIR clones commonly wrap a vanilla SID with a prefix/suffix
    // (e.g. PIR_Nasos_Neutral_Armor_V2, Exoskeleton_Dolg_Armor_WeightEffect).
    const std::string lo = lower_ascii(sid);
    size_t bestLen = 0;
    std::string bestGen;
    for (const auto &[k, gen] : gmap)
    {
        if (k.size() > bestLen && has_ci(lo, lower_ascii(k).c_str()))
        {
            bestLen = k.size();
            bestGen = gen;
        }
    }
    if (!bestGen.empty())
        return bestGen;

    const bool isHeavy = has_ci(lo, "heavy") || has_ci(lo, "battle");
    if (has_ci(lo, "exo"))
    {
        if (has_ci(lo, "dolg") || has_ci(lo, "duty"))
            return isHeavy ? "DOL_04_a_MeshGenerator" : "DOL_07_a_MeshGenerator";
        if (has_ci(lo, "svoboda") || has_ci(lo, "freedom"))
            return isHeavy ? "SVO_03_a_MeshGenerator" : "SVO_07_a_MeshGenerator";
        if (has_ci(lo, "monolith"))
            return isHeavy ? "MON_05_a_MeshGenerator" : "MON_06_a_MeshGenerator";
        if (has_ci(lo, "merc"))
            return isHeavy ? "MER_04_a_MeshGenerator" : "MER_02_a_MeshGenerator";
        if (has_ci(lo, "varta") || has_ci(lo, "ward"))
            return "WAR_02_a_MeshGenerator";
        if (has_ci(lo, "spark") || has_ci(lo, "iskra"))
            return "ISK_23_a_MeshGenerator";
        return "STA_05_a_MeshGenerator";
    }
    if (has_ci(lo, "seva"))
    {
        if (has_ci(lo, "dolg") || has_ci(lo, "duty"))
            return "DOL_06_a_MeshGenerator";
        if (has_ci(lo, "svoboda") || has_ci(lo, "freedom"))
            return "SVO_06_a_MeshGenerator";
        if (has_ci(lo, "spark") || has_ci(lo, "iskra"))
            return "ISK_19_a_MeshGenerator";
        if (has_ci(lo, "sci") || has_ci(lo, "ssp") || has_ci(lo, "eco"))
            return "SCI_19_a_MeshGenerator";
        return "STA_04_a_MeshGenerator";
    }
    if (has_ci(lo, "scientific") || has_ci(lo, "ssp") || has_ci(lo, "hazmat") || has_ci(lo, "eco"))
        return isHeavy ? "SCI_18_a_MeshGenerator" : "SCI_17_a_MeshGenerator";
    if (has_ci(lo, "bandit"))
    {
        if (has_ci(lo, "cloak") || has_ci(lo, "trench"))
            return "BAN_03_a_MeshGenerator";
        if (has_ci(lo, "jacket"))
            return "BAN_10_a_MeshGenerator";
        return "BAN_06_a_MeshGenerator";
    }
    if (has_ci(lo, "military") || has_ci(lo, "berill") || has_ci(lo, "skat") || has_ci(lo, "bulat"))
        return (isHeavy || has_ci(lo, "skat") || has_ci(lo, "bulat")) ? "MIL_04_a_MeshGenerator"
                                                                      : "MIL_01_a_MeshGenerator";
    if (has_ci(lo, "dolg") || has_ci(lo, "duty"))
        return isHeavy ? "DOL_03_a_MeshGenerator" : "DOL_01_a_MeshGenerator";
    if (has_ci(lo, "svoboda") || has_ci(lo, "freedom"))
        return isHeavy ? "SVO_02_a_MeshGenerator" : "SVO_04_a_MeshGenerator";
    if (has_ci(lo, "varta") || has_ci(lo, "ward"))
        return "WAR_01_a_MeshGenerator";
    if (has_ci(lo, "merc"))
        return isHeavy ? "MER_03_a_MeshGenerator" : "MER_01_a_MeshGenerator";
    if (has_ci(lo, "monolith"))
        return isHeavy ? "MON_04_a_MeshGenerator" : "MON_01_a_MeshGenerator";
    if (has_ci(lo, "spark") || has_ci(lo, "iskra"))
        return isHeavy ? "ISK_22_a_MeshGenerator" : "ISK_20_a_MeshGenerator";
    if (has_ci(lo, "zorya") || has_ci(lo, "sunrise"))
        return "STA_02_a_MeshGenerator";
    if (has_ci(lo, "nasos") || has_ci(lo, "ozorka") || has_ci(lo, "zircon"))
        return "STA_01_a_MeshGenerator";
    if (has_ci(lo, "jacket") || has_ci(lo, "rookie") || has_ci(lo, "newbee") || has_ci(lo, "novice"))
        return kDefaultSuitGen;
    return {};
}

inline std::string resolve_helmet_mesh(const std::string &sid)
{
    if (sid.empty())
        return {};
    static const std::pair<const char *, const char *> kVanillaHelmets[] = {
        {"Light_Neutral_Helmet", "Mas_sta_03_d_fac_30_04"},
        {"Light_Military_Helmet", "Mas_mil_01_a_fac_30_04"},
        {"Light_Duty_Helmet", "Fac_30_08_mas_01_a"},
        {"Light_Bandit_Helmet", "Mas_ban_01_a_fac_30_04"},
        {"Light_Mercenaries_Helmet", "Hea_mer_01_b_Hea_mer_01_c"},
        {"Battle_Military_Helmet", "Hea_mil_04_a_fac_30_02_fac_30_04"},
        {"Heavy_Military_Helmet", "Hea_mil_04_g_fac_30_04"},
        {"Heavy_Duty_Helmet", "Hea_dol_03_a_with_Hea_dol_03_b"},
        {"Heavy_Svoboda_Helmet", "Hea_svo_02_b_fac_20_01_with_Hea_dol_03_b"},
        {"Heavy_Varta_Helmet", "Fac_30_08_mas_03_a_with_Fac_30_08_mas_03_b"},
    };
    for (const auto &[k, mesh] : kVanillaHelmets)
        if (sid == k)
            return mesh;

    const std::string lo = lower_ascii(sid);
    for (const auto &[k, mesh] : kVanillaHelmets)
        if (has_ci(lo, lower_ascii(k).c_str()))
            return mesh;

    if (has_ci(lo, "varta") || has_ci(lo, "ward"))
        return "Fac_30_08_mas_03_a_with_Fac_30_08_mas_03_b";
    if (has_ci(lo, "duty") || has_ci(lo, "dolg"))
        return has_ci(lo, "heavy") ? "Hea_dol_03_a_with_Hea_dol_03_b" : "Fac_30_08_mas_01_a";
    if (has_ci(lo, "svoboda") || has_ci(lo, "freedom"))
        return "Hea_svo_02_b_fac_20_01_with_Hea_dol_03_b";
    if (has_ci(lo, "military") || has_ci(lo, "mil_") || has_ci(lo, "sphere") || has_ci(lo, "m20") ||
        has_ci(lo, "berill"))
    {
        if (has_ci(lo, "battle") || has_ci(lo, "sphere") || has_ci(lo, "m20"))
            return "Hea_mil_04_a_fac_30_02_fac_30_04";
        if (has_ci(lo, "heavy"))
            return "Hea_mil_04_g_fac_30_04";
        return "Mas_mil_01_a_fac_30_04";
    }
    if (has_ci(lo, "merc"))
        return "Hea_mer_01_b_Hea_mer_01_c";
    if (has_ci(lo, "bandit") || has_ci(lo, "balaclava"))
        return "Mas_ban_01_a_fac_30_04";
    return kDefaultHelmetMesh;
}

inline const char *closed_suit_face(const std::string &suitGen)
{
    if (suitGen == "DOL_06_a_MeshGenerator" || suitGen == "STA_04_a_MeshGenerator" ||
        suitGen == "SVO_06_a_MeshGenerator")
        return "Fac_20_00_with_Hea_sta_04_a_with_Mas_sta_04_fac_20_00_with_Bpa_sta_04_a";
    if (suitGen == "ISK_18_a_MeshGenerator" || suitGen == "SCI_18_a_MeshGenerator")
        return "Fac_20_01_with_Mas_sci_18_a_fac_20_01";
    if (suitGen == "ISK_19_a_MeshGenerator" || suitGen == "SCI_19_a_MeshGenerator")
        return "Fac_20_00_with_Hea_sci_19_a_with_Mas_sta_04_fac_20_00";
    return "";
}

struct ResolvedArmor
{
    std::string suitGen;
    std::string helmetMesh;
    bool mapped = false;
    std::string key() const
    {
        return suitGen + "|" + helmetMesh;
    }
};

inline ResolvedArmor resolve_worn(const std::string &eqs, const std::unordered_map<std::string, std::string> &gmap)
{
    ResolvedArmor r;
    if (eqs.empty())
        return r;
    if (eqs == "-")
    {
        r.suitGen = kDefaultSuitGen;
        r.mapped = true;
        return r;
    }
    const s2m_worn::Worn want = s2m_worn::parse(eqs);
    if (want.empty())
        return r;

    auto s5 = want.find(kSlotHelmet);
    if (s5 != want.end())
        r.helmetMesh = resolve_helmet_mesh(s5->second);

    auto s6 = want.find(kSlotArmor);
    if (s6 != want.end())
    {
        r.suitGen = resolve_suit_gen(s6->second, gmap);
    }
    else
    {
        for (const auto &[slot, sid] : want)
        {
            if (slot == kSlotHelmet)
                continue;
            std::string g = resolve_suit_gen(sid, gmap);
            if (!g.empty())
            {
                r.suitGen = std::move(g);
                break;
            }
        }
        if (r.suitGen.empty() && !r.helmetMesh.empty())
            r.suitGen = kDefaultSuitGen;
    }

    if (r.suitGen.empty())
    {
        if (!r.helmetMesh.empty())
        {
            r.suitGen = kDefaultSuitGen;
        }
        else
        {
            return r;
        }
    }
    if (closed_suit_face(r.suitGen)[0] != '\0')
        r.helmetMesh.clear();
    r.mapped = true;
    return r;
}

inline bool should_redress(const std::string &curKey, const std::string &wantKey)
{
    return !wantKey.empty() && curKey != wantKey;
}

inline std::vector<std::string> canonicalize_picks(const std::string &suitGen, const std::vector<std::string> &rolled,
                                                   const std::string &helmetMesh)
{
    std::string bodyArmor;
    std::string cloPick;
    std::string torPick;
    std::string legPick;
    std::string handPick;
    for (const std::string &p : rolled)
    {
        if (p.empty() || p == "-" || p == "Empty")
            continue;
        if (bodyArmor.empty() && p.rfind("Ful_", 0) == 0)
            bodyArmor = p;
        else if (cloPick.empty() && p.rfind("Clo_", 0) == 0)
            cloPick = p;
        else if (torPick.empty() && p.rfind("Tor_", 0) == 0)
            torPick = p;
        else if (legPick.empty() && p.rfind("Leg_", 0) == 0)
            legPick = p;
        else if (handPick.empty() && (p.rfind("Glo_", 0) == 0 || p.rfind("Han_", 0) == 0))
            handPick = p;
    }
    // Unique named-NPC story generators have no Ful_* BodyArmor slot; keep their rolled picks intact.
    if (bodyArmor.empty())
        return rolled;

    std::vector<std::string> out;
    out.reserve(7);
    out.push_back(bodyArmor);

    const char *closedFace = closed_suit_face(suitGen);
    if (closedFace[0] != '\0')
    {
        out.push_back(closedFace);
    }
    else if (suitGen == "SCI_17_a_MeshGenerator" && helmetMesh.empty())
    {
        out.push_back("Fac_30_03_with_Mas_sci_17_a_fac_30_03_Hea_sci_17_a");
    }
    else if (!helmetMesh.empty() && helmetMesh.rfind("Fac_", 0) == 0)
    {
        out.push_back(helmetMesh);
    }
    else
    {
        out.push_back(kCanonicalFace);
        if (!helmetMesh.empty())
            out.push_back(helmetMesh);
    }

    if (!cloPick.empty())
    {
        if (suitGen == "STA_02_a_MeshGenerator")
            out.push_back("Clo_sta_02_b");
        else if (suitGen == "BAN_03_a_MeshGenerator")
            out.push_back("Clo_ban_03_a");
        else
            out.push_back(cloPick);
    }
    if (!torPick.empty())
    {
        if (suitGen == "BAN_01_a_MeshGenerator")
            out.push_back("Tor_ban_01_a");
        else if (suitGen == "BAN_10_a_MeshGenerator")
            out.push_back("Tor_ban_01_a_ban_10");
        else
            out.push_back(torPick);
    }
    if (!legPick.empty())
    {
        if (legPick.rfind("Leg_dol_01_", 0) == 0)
            out.push_back("Leg_dol_01_a");
        else
            out.push_back(legPick);
    }
    if (!handPick.empty())
    {
        if (handPick == "Glo_gen_01_g")
            out.push_back("Glo_gen_01_g");
        else if (handPick.rfind("Glo_sci_01_", 0) == 0 || handPick == "Han_02_b")
            out.push_back("Glo_sci_01_a");
        else if (handPick.rfind("Glo_tec_01_", 0) == 0)
            out.push_back("Glo_tec_01_a");
        else
            out.push_back(kCanonicalGloves);
    }
    return out;
}
} // namespace s2m_armor
