#pragma once
// Client-hold centre read, split from the module so the pawn-gone path can run without the game.
#include "s2m_cgcmc_logic.h"

namespace cgcmc
{
// The centre a client holds its surroundings around. `locate(x, y, z)` reads the local pawn's position and is
// never called when the pawn is gone. Returns false, and leaves `out` alone, for a missing pawn, a failed read, a
// non-finite position or the origin.
template <class Locate> inline bool client_centre(bool pawnValid, Locate &&locate, P &out)
{
    float x = 0.f, y = 0.f, z = 0.f;
    const bool read = pawnValid && locate(x, y, z);
    if (!centre_ok(read, x, y, z))
        return false;
    out = P{x, y, z};
    return true;
}
} // namespace cgcmc
