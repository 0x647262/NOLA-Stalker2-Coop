#pragma once
#include <string>
#include <vector>

#include "s2x.h"

bool s2m_qobj_is_objective(const x0::Ref &actor);
// Quest GUIDs (uppercase hex) carried by the actor's GuidActorComponents; empty when it has none.
std::vector<std::string> s2m_qobj_actor_guids(const x0::Ref &actor);
