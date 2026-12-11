#pragma once

#include "s2x.h"

namespace nola::x0_util
{
// The player's controller is inside a cinematic sequence and ignoring movement input.
inline bool pc_cinematic_locked(const x0::Ref &ch, const x0::Ref &pc)
{
    bool cin = false;
    return ch && pc && x0::prop(ch, "bInCinematicSequence", cin) && cin && x0::call_b(pc, L"IsMoveInputIgnored", false);
}

// Single-controller form: the sequence flag and the move-input check both read the same object.
inline bool pc_cinematic_locked(const x0::Ref &pc)
{
    return pc_cinematic_locked(pc, pc);
}
} // namespace nola::x0_util
