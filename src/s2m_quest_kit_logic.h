#pragma once

// Base kit and gear are never quest items. The player's starting kit, and every weapon or piece of equipment, is an
// ordinary item: the quest-item mirror must not copy or remove it between peers, and the shared stash must not carry
// the starting kit. One predicate answers both, so the quest side, the item side and the stash agree.

#include "s2m_equip_parse.h"
#include <string>
#include <string_view>
#include <unordered_set>

namespace s2m_quest_kit
{
// The player's starting kit and placeholder ids: never loot, never a quest item.
inline bool base_kit(std::string_view sid)
{
    if (sid.empty())
        return true;
    static constexpr std::string_view kKit[] = {
        "Bolt", "PDA", "Flashlight", "Knife", "EmptyHand", "Empty", "None", "Default", "Gun_SkifGun_HG", "EchoE01",
    };
    for (std::string_view k : kKit)
        if (sid == k)
            return true;
    return sid.rfind("Template", 0) == 0 || sid.rfind("Test_", 0) == 0 || sid.rfind("Debug_", 0) == 0;
}

// The kinds of `s2u_equip.tsv` that are weapons or worn/held equipment. Artifacts are not (a few are quest items).
inline bool gear_kind(std::string_view kind)
{
    return kind == "weapon" || kind == "armor" || kind == "binoculars" || kind == "detector" || kind == "nvg";
}

// Weapon and equipment ids read from `s2u_equip.tsv`.
struct Gear
{
    std::unordered_set<std::string> ids;
    void load(std::string_view text)
    {
        ids.clear();
        s2m_equip::parse(text, [&](s2m_equip::Row &&row) {
            if (gear_kind(row.kind))
                ids.insert(std::move(row.sid));
        });
    }
    // True for an item the quest-item mirror leaves alone.
    bool not_quest(const std::string &sid) const
    {
        return base_kit(sid) || ids.count(sid) != 0;
    }
};
} // namespace s2m_quest_kit
