#pragma once

#include <cstdint>

// Weak-reference validation for a UObject slot, kept free of engine types so
// the decision can be tested on its own.
//
// A reference remembers the object pointer, its GUObjectArray index, its FName
// and the slot serial. Stalker 2 hands out serial 0 for most actors, and the
// UE4SS serial allocator faults on this build, so a zero serial stays zero and
// the reference is validated by the other three facts instead: the slot still
// holds the same pointer, neither the slot nor the object carries a dead flag,
// and the object still has a class and the name it was captured with. For
// actors, whose spawned FNames carry a unique suffix, a slot recycled at the
// same address fails on the name. That is not guaranteed for objects with a
// fixed name (components, reloaded sublevel actors): a new object with the
// same name, a class and the same slot and address is accepted while the
// serial is 0. A non-zero serial only adds a stricter check.
namespace s2nwref
{
// What the object-array slot at the remembered index looks like now.
struct SlotObs
{
    bool sameObj = false; // slot->GetUObject() == remembered pointer
    int32_t serial = 0;   // slot serial now
    bool dead = false;    // slot carries a pending-kill or garbage internal flag
};

// What the remembered pointer looks like when dereferenced.
struct ObjObs
{
    bool dead = false;     // object flags carry a pending-kill or garbage bit
    bool hasClass = false; // class pointer is non-null
    bool nameEq = false;   // FName still equals the captured one
};

inline bool slot_ok(int32_t held, const SlotObs &s)
{
    if (!s.sameObj)
        return false;
    if (held != 0 && s.serial != held)
        return false;
    return !s.dead;
}

inline bool obj_ok(const ObjObs &o)
{
    return !o.dead && o.hasClass && o.nameEq;
}
} // namespace s2nwref
