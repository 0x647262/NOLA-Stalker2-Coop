#pragma once
#include <cstdint>

// Centralized Stalker 2 (Steam build 26123434 / 1.8.x) engine struct field offsets & RVAs
// for native inventory, weapon, equipment, dialogue, and trigger introspection.
namespace s2n::off
{
    // AObj -> ObjData -> Equipment/Inventory -> Backpack ItemContainer
    inline constexpr uintptr_t kObjData = 0x650;
    inline constexpr uintptr_t kObjEquip = 0x678;
    inline constexpr uintptr_t kObjMeshGen = 0x690;
    inline constexpr uintptr_t kEqPackCtr = 0x1c0;
    inline constexpr uintptr_t kEqSlotBase = 0x1d8;
    inline constexpr uintptr_t kEqSlotStride = 0x18;

    // ItemContainer TArray<ItemUID> (16-byte stride)
    inline constexpr uintptr_t kCtrArr = 0x110;
    inline constexpr uintptr_t kCtrCount = 0x118;

    // Item record flags (rec+0x40 / rec+0x41)
    inline constexpr uintptr_t kRecFlags40 = 0x40;   // bit 0 = bTakeable (0x1fb59ea)
    inline constexpr uintptr_t kRecFlags41 = 0x41;   // bit 1 = bQuestItem (0xf73f18 / 0x3491a6a)
    inline constexpr uint8_t kQuestItemBit = 0x02;
    inline constexpr uintptr_t kRecCount = 0x44;     // stack count (0xc5bd5e)

    // WeaponState offsets (0x4da52e)
    inline constexpr uintptr_t kWsAmmoSid = 0x144;
    inline constexpr uintptr_t kWsCaliber = 0x2a8;
    inline constexpr uintptr_t kWsRounds = 0x2dc;

    // Global string table second bank offset (negative handles)
    inline constexpr uintptr_t kStrTabNegBank = 0x20090;

    // Native function RVAs
    inline constexpr uintptr_t kFnFlagGet = 0xf73f18;
    inline constexpr uintptr_t kFnFlagSet = 0x3491a6a;
    inline constexpr uintptr_t kFnRemoveBySid = 0x35f488c;
    inline constexpr uintptr_t kFnRemoveByRec = 0xc5bd5e;
    inline constexpr uintptr_t kFnUnitTrig = 0x221fa8a;
    inline constexpr uintptr_t kGlobDialogMgr = 0xa2c85c8;
}
