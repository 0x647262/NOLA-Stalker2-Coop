#pragma once
#include <cstdint>

// Centralized Stalker 2 (Steam build 26123434 / 1.8.x) engine struct field offsets & RVAs
// for native inventory, weapon, equipment, dialogue, and trigger introspection.
namespace s2n::off
{
// Windows minimum valid userspace pointer floor and invalid item UID sentinel
inline constexpr uintptr_t kMinValidPtr = 0x10000;
inline constexpr uint32_t kUidInvalidMin = 0xfffffff0u;

// AActor native bitfield (bActorInitialized / spawn-ready bit, guarded by runtime self-checks)
inline constexpr uintptr_t kActorSpawnBitOff = 0x5c;
inline constexpr uint8_t kActorSpawnBitMask = 0x01;

// AObj -> ObjData -> Equipment/Inventory -> Backpack ItemContainer
inline constexpr uintptr_t kObjData = 0x650;
inline constexpr uintptr_t kObjEntId = 0x10;
inline constexpr uintptr_t kObjEquip = 0x678;
inline constexpr uintptr_t kObjProtoSid = 0x688;
inline constexpr uintptr_t kObjMeshGen = 0x690;
inline constexpr uintptr_t kObjHandItem = 0x7c8;
inline constexpr uintptr_t kObjHolsterFlags = 0x260;
// ObjData+0x1da: unit flag byte. The game creates a corpse's death-body marker only while bit 1 (0x02) is
// clear (test byte [ObjData+0x1da],2 before the call to the CreateDeathBodyMarker body at 0xd01344, also
// 0xd00c24, 0xd00de1, 0xd01296).
inline constexpr uintptr_t kObjUnitFlags = 0x1da;

// Headlamp / UHeadFlashlightComponent (verified on Shipping build)
// ObjData+0x80 bit 7 = bForceFlashlightState: skips autonomous NPC AI toggles in
// UHeadFlashlightComponent::TickComponent (0x3d330e) and AObj::SwitchFlashlight (0x68969e2)
inline constexpr uintptr_t kObjForceFlashOff = 0x80;
inline constexpr uint8_t kObjForceFlashBit = 0x80;
// UHeadFlashlightComponent::bLightsOn (stays 0 during Emission malfunction even while IsEnabledFlashlight +0xc8 == 1)
inline constexpr uintptr_t kFlLightsOn = 0x134;
inline constexpr uintptr_t kEqType = 0xf2;
inline constexpr uintptr_t kEqHandUid = 0x110;
inline constexpr uintptr_t kEqPackCtr = 0x1c0;
inline constexpr uintptr_t kEqSlotBase = 0x1d8;
inline constexpr uintptr_t kEqSlotStride = 0x18;
inline constexpr int kEqSlotMin = 1;
inline constexpr int kEqSlotMax = 16;

// UInteractionComponent, as the game's tap check reads it (RVA 0x57feda): TArray of condition objects, each answering
// vtable slot 1 with (pawn, 0); component vtable slot 0xa2 answers whether the pawn-state gate is skipped; the gate
// refuses while bit 4 of byte +0x251 of the pawn's ObjData (kObjData) is set. UObject flags sit at +8, bit 30 is
// pending kill.
inline constexpr uintptr_t kInterCondArr = 0x1f0;
inline constexpr uintptr_t kInterCondCount = 0x1f8;
inline constexpr int kInterCondMax = 64;
inline constexpr int kCondVtCheck = 1;
inline constexpr int kInterVtGateSkip = 0xa2;
inline constexpr uintptr_t kObjDataGateByte = 0x251;
inline constexpr uint8_t kObjDataGateBit = 0x10;
inline constexpr uintptr_t kUObjFlags = 0x8;
inline constexpr uint32_t kUObjPendingKillBit = 1u << 30;

// ItemContainer TArray<ItemUID> (16-byte stride) and InventoryNew widget container
inline constexpr uintptr_t kCtrType = 0xdc;
inline constexpr uintptr_t kCtrArr = 0x110;
inline constexpr uintptr_t kCtrCount = 0x118;
inline constexpr uintptr_t kCtrElemStride = 16;
inline constexpr uintptr_t kWidgetCtr = 0x6e0;

// Item record layout & flags (rec+0x40 / rec+0x41)
inline constexpr uintptr_t kRecPoolStride = 0x88;
inline constexpr uintptr_t kRecPoolHdr = 0x10;
inline constexpr uintptr_t kRecUid = 0x08;
inline constexpr uintptr_t kRecOwnerCtr = 0x20;
inline constexpr uintptr_t kRecWeaponData = 0x30;
inline constexpr uintptr_t kRecSid = 0x38;
inline constexpr uintptr_t kRecFlags40 = 0x40; // bit 0 = bTakeable (0x1fb59ea)
inline constexpr uintptr_t kRecFlags41 = 0x41; // bit 1 = bQuestItem (0xf73f18 / 0x3491a6a)
inline constexpr uint8_t kQuestItemBit = 0x02;
inline constexpr uintptr_t kRecCount = 0x44; // stack count (0xc5bd5e)

// WeaponState offsets (0x4da52e)
inline constexpr uintptr_t kWsAmmoSid = 0x144;
inline constexpr uintptr_t kWsCaliber = 0x2a8;
inline constexpr uintptr_t kWsRounds = 0x2dc;

// Global string table layout (positive + negative handle banks)
inline constexpr uintptr_t kStrTabCount = 0x20008;
inline constexpr uintptr_t kStrTabNegBank = 0x20090;
inline constexpr uintptr_t kStrTabEntryStride = 0x20;
inline constexpr uintptr_t kStrTabEntryLen = 0x08;

// CampaignManager / SaveLoadManager field offsets & save commit hook (s2m_csave.cpp, s2m_vault.cpp)
inline constexpr uint32_t kCmPath = 0xE0;
inline constexpr uint32_t kSlmPath = 0x118;
inline constexpr uint32_t kCmCount = 0x148;
inline constexpr uint32_t kCmCur = 0x150;
inline constexpr uint32_t kCmWriting = 0x238;
inline constexpr uint32_t kCmWriteAgain = 0x239;

// Native damage payload (FDamage / DRaw) field offsets (dmg.entry / dmg.build / dmg.dtor)
inline constexpr size_t kDdFloatsSize = 20; // 5 floats at +0x00: dmg, armor, ap, bleed, bleed_ch
inline constexpr uintptr_t kDdAtk = 0x20;
inline constexpr uintptr_t kDdBoneIdx = 0x40;
inline constexpr uintptr_t kDdBoneNum = 0x44;
inline constexpr uintptr_t kDdVec = 0x48;
inline constexpr size_t kDdVecSize = 48; // 6 doubles at +0x48
inline constexpr uintptr_t kDdType = 0x78;
inline constexpr uintptr_t kDdSrc = 0x79;
inline constexpr uintptr_t kDdB7a = 0x7a;
inline constexpr uintptr_t kDdB7b = 0x7b;

// UDialogFolderWidget NPC UID field offset (verified on Shipping build)
inline constexpr uintptr_t kDlgFolderNpcUidOff = 0x328;

// UEmissionManager field offsets (verified on Shipping build; Start/End in GameTimeSeconds)
inline constexpr uintptr_t kEmEnd = 0x124;
inline constexpr uintptr_t kEmStart = 0x138;
inline constexpr uintptr_t kEmOn = 0x13c;
inline constexpr uintptr_t kEmPaused = 0x150;

// Native function & global RVAs
inline constexpr uintptr_t kFnSlmEnqueueSave = 0x2f1fcd2;
inline constexpr uint8_t kSlmEnqueueSavePro[24] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                                   0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xec, 0xe8,
                                                   0x01, 0x00, 0x00, 0x4c, 0x89, 0xc6, 0x48, 0x89};
inline constexpr uintptr_t kFnFlagGet = 0xf73f18;
inline constexpr uintptr_t kFnFlagSet = 0x3491a6a;
inline constexpr uintptr_t kFnRemoveBySid = 0x35f488c;
inline constexpr uintptr_t kFnRemoveByRec = 0xc5bd5e;
inline constexpr uintptr_t kFnSidIntern = 0x25a231a;
inline constexpr uintptr_t kFnSidRef = 0x259c49c;
inline constexpr uintptr_t kFnSidRelease = 0x1ffefc6;
inline constexpr uintptr_t kFnUnitTrig = 0x221fa8a;
inline constexpr uintptr_t kGlobPlayerId = 0x9eda140;
inline constexpr uintptr_t kGlobDialogMgr = 0xa2c85c8;
inline constexpr uintptr_t kGlobRecPool = 0xa74b120;
inline constexpr uintptr_t kGlobStrTab = 0xb10f588;
static_assert(kGlobStrTab + kStrTabNegBank == 0xb12f618);
} // namespace s2n::off
