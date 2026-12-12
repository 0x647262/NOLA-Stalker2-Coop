#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "nola_seh.h"
#include <windows.h>

#include <cstddef>
#include <cstdint>

#include "s2n_offsets.h"

// Shared SEH-safe native equipment, backpack container, item record pool, and global string-table SID readers
// used by s2n_wpn.inc, s2n_join.cpp, s2x_istate_nat.cpp, s2m_items_x0.cpp, s2m_qbranch.cpp, s2m_solo.cpp, and
// s2n_nat.cpp.
namespace s2n::equip_raw
{
using ItemRecFn = uint8_t *(*)(void *, uint32_t);

inline bool sid_char_ok(wchar_t c)
{
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' ||
           c == L'.';
}

// Unchecked inner helpers (caller MUST guard with __try / __except).
inline uintptr_t pawn_core_unchecked(uintptr_t pawn)
{
    if (pawn < s2n::off::kMinValidPtr)
        return 0;
    uintptr_t core = *reinterpret_cast<const volatile uintptr_t *>(pawn + s2n::off::kObjData);
    return core < s2n::off::kMinValidPtr ? 0 : core;
}

inline uintptr_t pawn_equip_unchecked(uintptr_t pawn)
{
    uintptr_t core = pawn_core_unchecked(pawn);
    if (!core)
        return 0;
    uintptr_t eq = *reinterpret_cast<const volatile uintptr_t *>(core + s2n::off::kObjEquip);
    return eq < s2n::off::kMinValidPtr ? 0 : eq;
}

inline uintptr_t pawn_pack_ctr_unchecked(uintptr_t pawn)
{
    uintptr_t eq = pawn_equip_unchecked(pawn);
    if (!eq)
        return 0;
    uintptr_t ctr = *reinterpret_cast<const volatile uintptr_t *>(eq + s2n::off::kEqPackCtr);
    return ctr < s2n::off::kMinValidPtr ? 0 : ctr;
}

// Walks the native item record pool linked chunks (0x1000 entries per chunk) and validates
// that the slot's stored UID matches uid (rejects stale/recycled generation slots).
inline uintptr_t rec_raw_unchecked(uintptr_t poolBase, uint32_t uid)
{
    if (poolBase < s2n::off::kMinValidPtr || uid >= s2n::off::kUidInvalidMin)
        return 0;
    uint32_t u = uid & 0x7ffffffu;
    uintptr_t blk = poolBase;
    while (u > 0xfffu)
    {
        blk = *reinterpret_cast<const volatile uintptr_t *>(blk);
        if (blk < s2n::off::kMinValidPtr)
            return 0;
        u -= 0x1000u;
    }
    const uintptr_t r = blk + static_cast<uintptr_t>(u) * s2n::off::kRecPoolStride + s2n::off::kRecPoolHdr;
    return *reinterpret_cast<const volatile uint32_t *>(r + s2n::off::kRecUid) == uid ? r : 0;
}

// Reads NUL-terminated FString entry from the global string table (handles positive and negative
// handle banks with bounds checking against *(tab + kStrTabCount)).
// cap is the total capacity of out in wchar_t elements (including the NUL terminator).
// Returns wchar count written excluding NUL (>0), -2 if filterSidChars rejects a char or cap exceeded, -1 on error.
inline int sid_read_wide_unchecked(uintptr_t strTabBase, int32_t idx, wchar_t *out, int cap, bool filterSidChars)
{
    if (out && cap > 0)
        out[0] = 0;
    if (idx == 0 || !out || cap <= 1 || strTabBase < s2n::off::kMinValidPtr)
        return -1;
    const uintptr_t tab = strTabBase + (idx < 0 ? s2n::off::kStrTabNegBank : 0);
    const int32_t u = (idx >> 31) ^ idx;
    const int32_t cnt = *reinterpret_cast<const volatile int32_t *>(tab + s2n::off::kStrTabCount);
    if (u <= 0 || u >= cnt)
        return -1;
    const uintptr_t ch = *reinterpret_cast<const volatile uintptr_t *>(tab + static_cast<uintptr_t>(u >> 10) * 8);
    if (ch < s2n::off::kMinValidPtr)
        return -1;
    const uintptr_t en = ch + static_cast<uintptr_t>(u & 0x3ff) * s2n::off::kStrTabEntryStride;
    const wchar_t *s = *reinterpret_cast<const wchar_t *const volatile *>(en);
    const int32_t len = *reinterpret_cast<const volatile int32_t *>(en + s2n::off::kStrTabEntryLen);
    if (reinterpret_cast<uintptr_t>(s) < s2n::off::kMinValidPtr || len <= 0 || len > 256)
        return -1;
    if (!filterSidChars)
    {
        if (len < 2 || len > cap)
            return -1;
        int k = 0;
        for (; k < len - 1 && s[k]; ++k)
            out[k] = s[k];
        out[k] = 0;
        return k > 0 ? k : -1;
    }
    int k = 0;
    for (int i = 0; i < len && s[i]; ++i)
    {
        if (k >= cap - 1 || !sid_char_ok(s[i]))
        {
            out[0] = 0;
            return -2;
        }
        out[k++] = s[i];
    }
    out[k] = 0;
    return k > 0 ? k : -1;
}

// Reads NUL-terminated ASCII SID into char buffer (cap includes NUL terminator).
// Returns length (>0), -2 if filterSidChars rejects a char or cap exceeded, -1 on error.
inline int sid_read_ascii_unchecked(uintptr_t strTabBase, int32_t idx, char *out, int cap, bool filterSidChars)
{
    if (out && cap > 0)
        out[0] = 0;
    if (!out || cap <= 1)
        return -1;
    wchar_t wbuf[257];
    const int wcap = cap < 257 ? cap : 257;
    const int n = sid_read_wide_unchecked(strTabBase, idx, wbuf, wcap, filterSidChars);
    if (n <= 0)
        return n;
    for (int i = 0; i < n; ++i)
        out[i] = wbuf[i] < 128 ? static_cast<char>(wbuf[i]) : '?';
    out[n] = 0;
    return n;
}

// SEH-guarded wrappers (noinline prevents MSVC /EHsc C2712 in callers with C++ unwind objects).
__declspec(noinline) inline uintptr_t pawn_core_with_equip_seh(uintptr_t pawn)
{
    __try
    {
        uintptr_t core = pawn_core_unchecked(pawn);
        if (!core)
            return 0;
        uintptr_t eq = *reinterpret_cast<const volatile uintptr_t *>(core + s2n::off::kObjEquip);
        return eq < s2n::off::kMinValidPtr ? 0 : core;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

__declspec(noinline) inline uintptr_t pawn_equip_seh(uintptr_t pawn)
{
    __try
    {
        return pawn_equip_unchecked(pawn);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

__declspec(noinline) inline uintptr_t pawn_pack_ctr_seh(uintptr_t pawn)
{
    __try
    {
        return pawn_pack_ctr_unchecked(pawn);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

__declspec(noinline) inline bool equip_slots_seh(uintptr_t eqObj, uint32_t ids[17])
{
    if (eqObj < s2n::off::kMinValidPtr || !ids)
        return false;
    __try
    {
        for (int s = s2n::off::kEqSlotMin; s <= s2n::off::kEqSlotMax; ++s)
            ids[s] = *reinterpret_cast<const volatile uint32_t *>(eqObj + s2n::off::kEqSlotBase +
                                                                  static_cast<uintptr_t>(s) * s2n::off::kEqSlotStride);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

__declspec(noinline) inline bool pawn_equip_slots_seh(uintptr_t pawn, uint32_t ids[17])
{
    if (!ids)
        return false;
    __try
    {
        uintptr_t eq = pawn_equip_unchecked(pawn);
        if (!eq)
            return false;
        for (int s = s2n::off::kEqSlotMin; s <= s2n::off::kEqSlotMax; ++s)
            ids[s] = *reinterpret_cast<const volatile uint32_t *>(eq + s2n::off::kEqSlotBase +
                                                                  static_cast<uintptr_t>(s) * s2n::off::kEqSlotStride);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

__declspec(noinline) inline int equip_pack_uids_seh(uintptr_t eqObj, uint32_t *ids, int cap)
{
    if (eqObj < s2n::off::kMinValidPtr || !ids || cap <= 0)
        return -1;
    __try
    {
        uintptr_t ctr = *reinterpret_cast<const volatile uintptr_t *>(eqObj + s2n::off::kEqPackCtr);
        if (ctr < s2n::off::kMinValidPtr)
            return -1;
        uintptr_t arr = *reinterpret_cast<const volatile uintptr_t *>(ctr + s2n::off::kCtrArr);
        int32_t n = *reinterpret_cast<const volatile int32_t *>(ctr + s2n::off::kCtrCount);
        if (n < 0 || n > 4096 || (n > 0 && arr < s2n::off::kMinValidPtr))
            return -1;
        int k = 0;
        for (int i = 0; i < n && k < cap; ++i)
            ids[k++] = *reinterpret_cast<const volatile uint32_t *>(arr + static_cast<uintptr_t>(i) *
                                                                              s2n::off::kCtrElemStride);
        return k;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}

__declspec(noinline) inline int sid_read_wide_seh(uintptr_t strTabBase, int32_t idx, wchar_t *out, int cap,
                                                  bool filterSidChars)
{
    if (out && cap > 0)
        out[0] = 0;
    __try
    {
        return sid_read_wide_unchecked(strTabBase, idx, out, cap, filterSidChars);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        if (out && cap > 0)
            out[0] = 0;
        return -1;
    }
}

__declspec(noinline) inline int uid_sid_ascii_seh(uintptr_t strTabBase, ItemRecFn recFn, uint32_t uid, char *out,
                                                  int cap, bool filterSidChars)
{
    if (out && cap > 0)
        out[0] = 0;
    if (!recFn || uid >= s2n::off::kUidInvalidMin)
        return -1;
    __try
    {
        const uint8_t *rec = recFn(nullptr, uid);
        if (reinterpret_cast<uintptr_t>(rec) < s2n::off::kMinValidPtr)
            return -1;
        const int32_t idx = *reinterpret_cast<const volatile int32_t *>(rec + s2n::off::kRecSid);
        return sid_read_ascii_unchecked(strTabBase, idx, out, cap, filterSidChars);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        if (out && cap > 0)
            out[0] = 0;
        return -1;
    }
}

__declspec(noinline) inline int pawn_hand_sid_ascii_seh(uintptr_t strTabBase, ItemRecFn recFn, uintptr_t pawn,
                                                        char *out, int cap, bool filterSidChars)
{
    if (out && cap > 0)
        out[0] = 0;
    if (!recFn)
        return -1;
    __try
    {
        uintptr_t eq = pawn_equip_unchecked(pawn);
        if (!eq)
            return -1;
        const uint32_t uid = *reinterpret_cast<const volatile uint32_t *>(eq + s2n::off::kEqHandUid);
        if (uid >= s2n::off::kUidInvalidMin)
            return 0;
        const uint8_t *rec = recFn(nullptr, uid);
        if (reinterpret_cast<uintptr_t>(rec) < s2n::off::kMinValidPtr)
            return -1;
        const int32_t idx = *reinterpret_cast<const volatile int32_t *>(rec + s2n::off::kRecSid);
        return sid_read_ascii_unchecked(strTabBase, idx, out, cap, filterSidChars);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        if (out && cap > 0)
            out[0] = 0;
        return -1;
    }
}

__declspec(noinline) inline int pawn_proto_sid_ascii_seh(uintptr_t pawn, uintptr_t strTabBase, char *out, int cap,
                                                         bool filterSidChars = true)
{
    if (out && cap > 0)
        out[0] = 0;
    if (pawn < s2n::off::kMinValidPtr || strTabBase < s2n::off::kMinValidPtr || !out || cap <= 1)
        return -1;
    __try
    {
        uintptr_t core = pawn_core_unchecked(pawn);
        if (!core)
            return -1;
        const int32_t idx = *reinterpret_cast<const volatile int32_t *>(core + s2n::off::kObjProtoSid);
        if (idx == 0)
            return 0;
        return sid_read_ascii_unchecked(strTabBase, idx, out, cap, filterSidChars);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        if (out && cap > 0)
            out[0] = 0;
        return -1;
    }
}
} // namespace s2n::equip_raw
