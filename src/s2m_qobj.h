#pragma once
#include <string>
#include <vector>

#include "s2x.h"

bool s2m_qobj_is_objective(const x0::Ref &actor);
// A static quest pickup only the host collects (defined by the items module).
bool s2m_items_host_quest_ground(const x0::Ref &actor);
// Quest GUIDs (uppercase hex) carried by the actor's GuidActorComponents; empty when it has none.
std::vector<std::string> s2m_qobj_actor_guids(const x0::Ref &actor);
