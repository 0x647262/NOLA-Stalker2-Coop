#pragma once
// UE-only helpers shared by the reflection layers. This header needs the RE-UE4SS Unreal headers, so it stays out
// of s2x_int.h, which offline tests include.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>

namespace nola::ue
{
// Finds the byte and bit masks a bool parameter occupies inside a parameter block that starts `baseOff` bytes in.
// The masks come from what the property itself writes (a UE bool may be a bit field), so no layout is assumed.
// `limitSz` bounds the byte offset (a byte at or past it is not considered); a value <= 0 means no bound.
// With no usable byte (or a null property) the outputs stay at byte `baseOff`, read mask 0xFF, write bit 1.
inline void bool_prop_masks(RC::Unreal::FBoolProperty *bp, int baseOff, int limitSz, uint16_t &byteOff,
                            uint8_t &readMask, uint8_t &writeBit)
{
    byteOff = static_cast<uint16_t>(baseOff);
    readMask = 0xFF;
    writeBit = 1;
    if (!bp)
        return;
    const int sz = std::clamp(bp->GetSize(), 1, 8);
    uint8_t p0[8]{};
    bp->SetPropertyValue(p0, true);
    uint8_t p1[8];
    std::memset(p1, 0xFF, sizeof(p1));
    bp->SetPropertyValue(p1, false);
    for (int i = 0; i < sz; ++i)
    {
        const uint8_t rm = static_cast<uint8_t>(~p1[i]);
        if ((rm != 0 || p0[i] != 0) && (limitSz <= 0 || baseOff + i < limitSz))
        {
            byteOff = static_cast<uint16_t>(baseOff + i);
            readMask = rm ? rm : p0[i];
            writeBit = p0[i] ? p0[i] : rm;
            return;
        }
    }
}
} // namespace nola::ue
