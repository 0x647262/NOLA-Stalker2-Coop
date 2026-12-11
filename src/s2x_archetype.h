#pragma once

#include <array>
#include <string_view>

namespace nola::archetype
{
// Quest/boss human pawns whose blueprint class name does not contain "BP_AI_Human".
inline constexpr std::array<std::string_view, 7> kExtraHumanClasses = {
    "BP_AI_Faust_C", "BP_AI_Faust_Clone_C", "BP_AI_Korshunov_C",    "BP_AI_PsyPhantomHuman_C",
    "BP_AI_Scar_C",  "BP_AI_Strelok_C",     "BP_AI_Supersoldier_C",
};

// Blueprint roots for UE is_a checks. A modded subclass of BP_AI_Human_C also passes is_a.
inline constexpr std::array<const wchar_t *, 9> kHumanRootClassesW = {
    L"BP_AI_Human_C",       L"BP_AI_Human_PSYNPC_C", L"BP_AI_Faust_C",
    L"BP_AI_Faust_Clone_C", L"BP_AI_Korshunov_C",    L"BP_AI_PsyPhantomHuman_C",
    L"BP_AI_Scar_C",        L"BP_AI_Strelok_C",      L"BP_AI_Supersoldier_C",
};

inline bool is_human_class(std::string_view name)
{
    if (name.find("BP_AI_Human") != std::string_view::npos)
        return true;
    for (std::string_view cls : kExtraHumanClasses)
        if (name.find(cls) != std::string_view::npos)
            return true;
    return false;
}

inline bool is_mutant_class(std::string_view name)
{
    return name.find("BP_AI_") != std::string_view::npos && !is_human_class(name);
}
} // namespace nola::archetype
