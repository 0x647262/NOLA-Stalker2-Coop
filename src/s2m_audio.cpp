#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "nola_seh.h"
#include <windows.h>

#include "s2m_audio.h"
#include "s2m_audio_logic.h"
#include "s2m_bodies.h"
#include "s2m_bodies_logic.h"
#include "s2n_nat_api.h"
#include "s2x.h"
#include "s2x_archetype.h"
#include "s2x_extern.h"
#include "s2x_hot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" uint64_t s2m_audio_load_asset_none(const wchar_t *)
{
    return 0;
}
#pragma comment(linker, "/alternatename:s2x_load_asset=s2m_audio_load_asset_none")

namespace
{
using m01::lg::fmt;
using m01::lg::num;
using x0::Call;
using x0::Ref;
using x0::Rot;
using x0::Vec3;

void LOG(const std::string &s)
{
    x0::log(x0::LogLevel::Info, s);
}

std::string FS(const char *k)
{
    x0::Val v = x0::flag(k);
    if (v.k == x0::Val::nil)
        return "nil";
    if (v.k == x0::Val::f)
        return num(v.fv);
    return v.str();
}

std::wstring W(const std::string &s)
{
    std::wstring o;
    size_t i = 0;
    while (i < s.size())
    {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        int n = 0;
        if (c >= 0xF0)
        {
            cp = c & 0x07;
            n = 3;
        }
        else if (c >= 0xE0)
        {
            cp = c & 0x0F;
            n = 2;
        }
        else if (c >= 0xC0)
        {
            cp = c & 0x1F;
            n = 1;
        }
        i++;
        for (int k = 0; k < n && i < s.size(); k++, i++)
            cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            o += (wchar_t)(0xD800 + (cp >> 10));
            o += (wchar_t)(0xDC00 + (cp & 0x3FF));
        }
        else
            o += (wchar_t)cp;
    }
    return o;
}

bool valid(const Ref &r)
{
    return r.valid();
}
Ref local_pawn()
{
    return x0::first_of(L"BP_Stalker2Character_C");
}
bool loc(const Ref &r, Vec3 &v)
{
    return valid(r) && x0::call_v(r, L"K2_GetActorLocation", v);
}
bool rot(const Ref &r, Rot &o)
{
    if (!valid(r))
        return false;
    Call c(r, L"K2_GetActorRotation");
    return c.run() && c.rr(o);
}
bool bcall(const Ref &r, const wchar_t *fn, bool &out)
{
    if (!valid(r))
        return false;
    Call c(r, fn);
    if (!c.run())
        return false;
    out = c.rb();
    return true;
}
Ref pref(const Ref &r, const char *p)
{
    Ref o;
    if (valid(r) && x0::prop<Ref>(r, p, o) && valid(o))
        return o;
    return Ref{};
}
std::vector<Ref> comps(const Ref &o, const wchar_t *cls)
{
    Ref c = x0::find_path(cls);
    if (!valid(c) || !valid(o))
        return {};
    if (!x0::class_is_a(c, L"ActorComponent"))
    {
        x0::log_everyf(x0::LogLevel::Warn, "audio.comps_nc", 300.0, "audio.comps_not_component cls=%ls", cls);
        return {};
    }
    Call k(o, L"K2_GetComponentsByClass");
    k.o(L"ComponentClass", c);
    if (!k.run())
        return {};
    return k.rarr();
}

// -------------------------------------------------------------------------
// #10 Detector Beeps + S2.2 Player Campfire Guitar via shared PostEvent detour (#DB)
// -------------------------------------------------------------------------
using s2m_audio_logic::ak_fnv1;

struct DbEvRow
{
    uint32_t shortId;
    uint8_t kind; // 1=det_art, 2=det_anom, 3=guitar_foley, 4=guitar_play, 5=art_inspect
    const wchar_t *assetPath;
};

static constexpr DbEvRow kDbEvs[] = {
    /*  0 */ {ak_fnv1("SFX_AnomalyDetector_Signal"), 2,
              L"/Game/_STALKER2/Audio/WwiseAudio/Events/detectors/AnomalyDetectorSignal/"
              L"SFX_AnomalyDetector_Signal.SFX_AnomalyDetector_Signal"},
    /*  1 */
    {ak_fnv1("SFX_DetectorBear_Signal"), 1,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/detectors/DetectorBear/SFX_DetectorBear_Signal.SFX_DetectorBear_Signal"},
    /*  2 */
    {ak_fnv1("SFX_DetectorEcho_Signal"), 1,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/detectors/DetectorEcho/SFX_DetectorEcho_Signal.SFX_DetectorEcho_Signal"},
    /*  3 */
    {ak_fnv1("SFX_DetectorGilka_Signal"), 1,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/detectors/DetectorGilka/"
     L"SFX_DetectorGilka_Signal.SFX_DetectorGilka_Signal"},
    /*  4 */
    {ak_fnv1("SFX_DetectorOko_Signal"), 1,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/detectors/DetectorOko/SFX_DetectorOko_Signal.SFX_DetectorOko_Signal"},
    /*  5 */
    {ak_fnv1("SFX_DetectorVeles_Signal"), 1,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/detectors/DetectorVeles/"
     L"SFX_DetectorVeles_Signal.SFX_DetectorVeles_Signal"},
    /*  6 */
    {ak_fnv1("SFX_GP_Chords_A_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/A/"
     L"SFX_GP_Chords_A_Down.SFX_GP_Chords_A_Down"},
    /*  7 */
    {ak_fnv1("SFX_GP_Chords_A_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/A/SFX_GP_Chords_A_Up.SFX_GP_Chords_A_Up"},
    /*  8 */
    {ak_fnv1("SFX_GP_Chords_Bm_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/Bm/"
     L"SFX_GP_Chords_Bm_Down.SFX_GP_Chords_Bm_Down"},
    /*  9 */
    {ak_fnv1("SFX_GP_Chords_Bm_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/Bm/"
     L"SFX_GP_Chords_Bm_Up.SFX_GP_Chords_Bm_Up"},
    /* 10 */
    {ak_fnv1("SFX_GP_Chords_C_dies_minor_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/C_m/"
     L"SFX_GP_Chords_C_dies_minor_Down.SFX_GP_Chords_C_dies_minor_Down"},
    /* 11 */
    {ak_fnv1("SFX_GP_Chords_C_dies_minor_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/C_m/"
     L"SFX_GP_Chords_C_dies_minor_Up.SFX_GP_Chords_C_dies_minor_Up"},
    /* 12 */
    {ak_fnv1("SFX_GP_Chords_D_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/D/"
     L"SFX_GP_Chords_D_Down.SFX_GP_Chords_D_Down"},
    /* 13 */
    {ak_fnv1("SFX_GP_Chords_D_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/D/SFX_GP_Chords_D_Up.SFX_GP_Chords_D_Up"},
    /* 14 */
    {ak_fnv1("SFX_GP_Chords_E_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/E/"
     L"SFX_GP_Chords_E_Down.SFX_GP_Chords_E_Down"},
    /* 15 */
    {ak_fnv1("SFX_GP_Chords_E_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/E/SFX_GP_Chords_E_Up.SFX_GP_Chords_E_Up"},
    /* 16 */
    {ak_fnv1("SFX_GP_Chords_F_dies_minor_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/F_m/"
     L"SFX_GP_Chords_F_dies_minor_Down.SFX_GP_Chords_F_dies_minor_Down"},
    /* 17 */
    {ak_fnv1("SFX_GP_Chords_F_dies_minor_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/A_major/F_m/"
     L"SFX_GP_Chords_F_dies_minor_Up.SFX_GP_Chords_F_dies_minor_Up"},
    /* 18 */
    {ak_fnv1("SFX_GP_Chords_Am_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/Am/"
     L"SFX_GP_Chords_Am_Down.SFX_GP_Chords_Am_Down"},
    /* 19 */
    {ak_fnv1("SFX_GP_Chords_Am_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/Am/"
     L"SFX_GP_Chords_Am_Up.SFX_GP_Chords_Am_Up"},
    /* 20 */
    {ak_fnv1("SFX_GP_Chords_C_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/C/"
     L"SFX_GP_Chords_C_Down.SFX_GP_Chords_C_Down"},
    /* 21 */
    {ak_fnv1("SFX_GP_Chords_C_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/C/SFX_GP_Chords_C_Up.SFX_GP_Chords_C_Up"},
    /* 22 */
    {ak_fnv1("SFX_GP_Chords_Dm_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/Dm/"
     L"SFX_GP_Chords_Dm_Down.SFX_GP_Chords_Dm_Down"},
    /* 23 */
    {ak_fnv1("SFX_GP_Chords_Dm_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/Dm/"
     L"SFX_GP_Chords_Dm_Up.SFX_GP_Chords_Dm_Up"},
    /* 24 */
    {ak_fnv1("SFX_GP_Chords_Em_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/Em/"
     L"SFX_GP_Chords_Em_Down.SFX_GP_Chords_Em_Down"},
    /* 25 */
    {ak_fnv1("SFX_GP_Chords_Em_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/Em/"
     L"SFX_GP_Chords_Em_Up.SFX_GP_Chords_Em_Up"},
    /* 26 */
    {ak_fnv1("SFX_GP_Chords_F_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/F/"
     L"SFX_GP_Chords_F_Down.SFX_GP_Chords_F_Down"},
    /* 27 */
    {ak_fnv1("SFX_GP_Chords_F_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/F/SFX_GP_Chords_F_Up.SFX_GP_Chords_F_Up"},
    /* 28 */
    {ak_fnv1("SFX_GP_Chords_G_Down"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/G/"
     L"SFX_GP_Chords_G_Down.SFX_GP_Chords_G_Down"},
    /* 29 */
    {ak_fnv1("SFX_GP_Chords_G_Up"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Chords/C_major/G/SFX_GP_Chords_G_Up.SFX_GP_Chords_G_Up"},
    /* 30 */
    {ak_fnv1("SFX_GP_CA_Foley_Git_Hide"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/SFX_GP_CA_Foley_Git_Hide.SFX_GP_CA_Foley_Git_Hide"},
    /* 31 */
    {ak_fnv1("SFX_GP_CA_Foley_Git_Take"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/SFX_GP_CA_Foley_Git_Take.SFX_GP_CA_Foley_Git_Take"},
    /* 32 */
    {ak_fnv1("SFX_GP_Cloth_Sit_Down"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/SFX_GP_Cloth_Sit_Down.SFX_GP_Cloth_Sit_Down"},
    /* 33 */
    {ak_fnv1("SFX_GP_Foley_Git_Gliss_Hide"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/"
     L"SFX_GP_Foley_Git_Gliss_Hide.SFX_GP_Foley_Git_Gliss_Hide"},
    /* 34 */
    {ak_fnv1("SFX_GP_Foley_Git_Gliss_Prepare"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/"
     L"SFX_GP_Foley_Git_Gliss_Prepare.SFX_GP_Foley_Git_Gliss_Prepare"},
    /* 35 */
    {ak_fnv1("SFX_GP_Foley_Git_Hand_Tap"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/"
     L"SFX_GP_Foley_Git_Hand_Tap.SFX_GP_Foley_Git_Hand_Tap"},
    /* 36 */
    {ak_fnv1("SFX_GP_Foley_Git_Sit_Down"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/"
     L"SFX_GP_Foley_Git_Sit_Down.SFX_GP_Foley_Git_Sit_Down"},
    /* 37 */
    {ak_fnv1("SFX_GP_Stand_Up"), 3,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Foley/SFX_GP_Stand_Up.SFX_GP_Stand_Up"},
    /* 38 */
    {ak_fnv1("SFX_GP_Chords_A_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/A/SFX_GP_Chords_A_Gliss.SFX_GP_Chords_A_Gliss"},
    /* 39 */
    {ak_fnv1("SFX_GP_Chords_Am_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/Am/SFX_GP_Chords_Am_Gliss.SFX_GP_Chords_Am_Gliss"},
    /* 40 */
    {ak_fnv1("SFX_GP_Chords_Bm_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/Bm/SFX_GP_Chords_Bm_Gliss.SFX_GP_Chords_Bm_Gliss"},
    /* 41 */
    {ak_fnv1("SFX_GP_Chords_C_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/C/SFX_GP_Chords_C_Gliss.SFX_GP_Chords_C_Gliss"},
    /* 42 */
    {ak_fnv1("SFX_GP_Chords_C_dies_minor_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/C_dies_minor/"
     L"SFX_GP_Chords_C_dies_minor_Gliss.SFX_GP_Chords_C_dies_minor_Gliss"},
    /* 43 */
    {ak_fnv1("SFX_GP_Chords_D_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/D/SFX_GP_Chords_D_Gliss.SFX_GP_Chords_D_Gliss"},
    /* 44 */
    {ak_fnv1("SFX_GP_Chords_Default_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/Default/"
     L"SFX_GP_Chords_Default_Gliss.SFX_GP_Chords_Default_Gliss"},
    /* 45 */
    {ak_fnv1("SFX_GP_Chords_Dm_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/Dm/SFX_GP_Chords_Dm_Gliss.SFX_GP_Chords_Dm_Gliss"},
    /* 46 */
    {ak_fnv1("SFX_GP_Chords_E_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/E/SFX_GP_Chords_E_Gliss.SFX_GP_Chords_E_Gliss"},
    /* 47 */
    {ak_fnv1("SFX_GP_Chords_Em_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/Em/SFX_GP_Chords_Em_Gliss.SFX_GP_Chords_Em_Gliss"},
    /* 48 */
    {ak_fnv1("SFX_GP_Chords_F_dies_minor_Gliss"), 4,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Playing_Guitar/Gliss/F_dies_minor/"
     L"SFX_GP_Chords_F_dies_minor_Gliss.SFX_GP_Chords_F_dies_minor_Gliss"},
    /* 49 */
    {ak_fnv1("SFX_Artifact_Inspect_In"), 5,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Artifacts/SFX_Artifact_Inspect_In.SFX_Artifact_Inspect_In"},
    /* 50 */
    {ak_fnv1("SFX_Artifact_Inspect_Out"), 5,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Artifacts/SFX_Artifact_Inspect_Out.SFX_Artifact_Inspect_Out"},
    /* 51 */
    {ak_fnv1("SFX_Artifact_HandGrab"), 5,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Artifacts/SFX_Artifact_HandGrab.SFX_Artifact_HandGrab"},
    /* 52 */
    {ak_fnv1("SFX_Artifact_GrabReaction"), 5,
     L"/Game/_STALKER2/Audio/WwiseAudio/Events/Artifacts/SFX_Artifact_GrabReaction.SFX_Artifact_GrabReaction"},
};
constexpr uint16_t kDbEvCount = static_cast<uint16_t>(sizeof(kDbEvs) / sizeof(kDbEvs[0]));
static_assert(kDbEvCount == 53, "expected 6 detector + 43 guitar + 4 artifact inspect Wwise events");
constexpr uint16_t kDbGuitarFirst = 6;
constexpr uint16_t kDbGuitarEnd = 49;
constexpr uint16_t kDbArtInspectInIdx = 49;
constexpr uint16_t kDbArtInspectOutIdx = 50;
constexpr uint16_t kDbGuitarTakeIdx = 31;
constexpr uint16_t kDbGuitarSitIdx = 36;

int db_find_ev(uint32_t shortId)
{
    for (uint16_t i = 0; i < kDbEvCount; ++i)
        if (kDbEvs[i].shortId == shortId)
            return static_cast<int>(i);
    return -1;
}

using AkPostEventFn = uint32_t (*)(uint32_t, uint64_t, uint32_t, void *, void *, void *, uint32_t);
constexpr uintptr_t kAkPostEventRva = 0x271aed0;
const uint8_t kAkPostEventSig[] = {0x40, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57, 0x48, 0x83, 0xec, 0x38};
const char *const kAkPostEventExport =
    "?PostEvent@SoundEngine@AK@@YAII_KIP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXPEAUAkCustomParamType@@I@Z";

uint64_t g_dbTramp = 0;
x0::hot::Detour *g_dbDet = nullptr;
bool g_dbTried = false;
std::atomic<bool> g_dbShuttingDown{false};
thread_local bool t_dbInMirror = false;

std::atomic<bool> g_dbAllowDetArt{true};
std::atomic<bool> g_dbAllowDetAnom{true};
std::atomic<bool> g_dbAllowGuitar{true};
std::atomic<bool> g_dbAllowArtInspect{true};
std::atomic<bool> g_dbLocalDetOn{false};
std::atomic<bool> g_dbLocalArtInspectOn{false};
std::atomic<bool> g_dbHasLocalPawn{false};

constexpr int kDbMaxAkObjs = 16;
struct DbAkSnap
{
    int n = 0;
    uint64_t ids[kDbMaxAkObjs]{};
};
DbAkSnap g_dbAkBuf[2]{};
std::atomic<int> g_dbAkIdx{0};

std::atomic<uint64_t> g_dbLastDetMs{0};
constexpr uint32_t kDbRingSize = 64;
struct DbRingItem
{
    std::atomic<uint32_t> ready{0};
    uint16_t idx = 0;
};
DbRingItem g_dbRing[kDbRingSize]{};
std::atomic<uint32_t> g_dbRingWrite{0};
std::atomic<uint32_t> g_dbRingRead{0};
std::atomic<uint32_t> g_dbTxSeq{0};
std::atomic<uint32_t> g_dbDropCount{0};

// -------------------------------------------------------------------------
// Mutant vocal relay (roars, screams, howls, growls, barks). The host's PostEvent detour sees every
// Wwise post; a vocal posted on a mutant's AkComponent is queued for the main thread. The copy of a
// mutant runs no AI on the client, so nothing posts these there.
// -------------------------------------------------------------------------
constexpr int kMvMaxAk = 160;
constexpr size_t kMvMaxActors = 16;
struct MvAkSnap
{
    int n = 0;
    uint64_t ak[kMvMaxAk]{};
    uint32_t nm[kMvMaxAk]{};
};
MvAkSnap g_mvAkBuf[2]{};
std::atomic<int> g_mvAkIdx{0};
std::atomic<int> g_mvRole{0}; // 0 off, 1 host, 2 client

constexpr uint32_t kMvRingSize = 64;
struct MvRingItem
{
    std::atomic<uint32_t> ready{0};
    uint16_t ev = 0;
    uint32_t nm = 0;
    uint64_t obj = 0;
};
MvRingItem g_mvRing[kMvRingSize]{};
std::atomic<uint32_t> g_mvRingWrite{0};
std::atomic<uint32_t> g_mvRingRead{0};
std::atomic<uint32_t> g_mvRingDrop{0};
// Client: tick of the last vocal posted by the game itself, per table row.
std::atomic<uint64_t> g_mvNativeMs[s2m_audio_logic::kMvEvCount]{};
// Host: the last few event ids posted on a mutant that are not in the vocal table, for the log.
constexpr uint32_t kMvOtherSlots = 8;
std::atomic<uint32_t> g_mvOtherIds[kMvOtherSlots]{};
std::atomic<uint32_t> g_mvOtherW{0};
std::atomic<uint32_t> g_mvOtherN{0};
uint64_t g_voLogW = 0;

// -------------------------------------------------------------------------
// Spoken-line tap (joiner). Every Wwise post the receiver's own game makes is kept in a small ring so
// a mirrored NPC voice line can be compared with what the copy of the NPC already played. The ring is
// written from whatever thread posts; the main thread drains it by cursor. Posts that NOLA makes
// itself to play a mirrored line are flagged by the caller and never enter the ring.
// -------------------------------------------------------------------------
constexpr uint64_t kVoRing = 512;
struct VoSlot
{
    std::atomic<uint64_t> stamp{0};
    std::atomic<uint32_t> id{0};
    std::atomic<uint64_t> obj{0};
    std::atomic<uint64_t> at{0};
};
VoSlot g_voRing[kVoRing]{};
std::atomic<uint64_t> g_voW{0};
std::atomic<bool> g_voTap{false};
thread_local bool t_voMirror = false;

void vo_note_post(uint32_t id, uint64_t obj)
{
    if (!g_voTap.load(std::memory_order_relaxed) || t_voMirror)
        return;
    const uint64_t w = g_voW.fetch_add(1, std::memory_order_acq_rel);
    VoSlot &s = g_voRing[w % kVoRing];
    s.stamp.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    s.id.store(id, std::memory_order_relaxed);
    s.obj.store(obj, std::memory_order_relaxed);
    s.at.store(GetTickCount64(), std::memory_order_relaxed);
    s.stamp.store(w + 1, std::memory_order_release);
}

void mv_note_post(uint32_t id, uint64_t obj)
{
    const int role = g_mvRole.load(std::memory_order_relaxed);
    if (role == 0)
        return;
    const int ev = s2m_audio_logic::mv_find(id);
    if (role == 2)
    {
        if (ev >= 0)
            g_mvNativeMs[ev].store(GetTickCount64(), std::memory_order_relaxed);
        return;
    }
    const MvAkSnap &snap = g_mvAkBuf[g_mvAkIdx.load(std::memory_order_acquire)];
    const int n = std::clamp(snap.n, 0, kMvMaxAk);
    uint32_t nm = 0;
    for (int i = 0; i < n; ++i)
    {
        if (snap.ak[i] == obj)
        {
            nm = snap.nm[i];
            break;
        }
    }
    if (ev < 0)
    {
        if (nm)
        {
            g_mvOtherIds[g_mvOtherW.fetch_add(1, std::memory_order_relaxed) % kMvOtherSlots].store(
                id, std::memory_order_relaxed);
            g_mvOtherN.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }
    uint32_t w = g_mvRingWrite.load(std::memory_order_relaxed);
    for (;;)
    {
        if (w - g_mvRingRead.load(std::memory_order_acquire) >= kMvRingSize)
        {
            g_mvRingDrop.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (g_mvRingWrite.compare_exchange_weak(w, w + 1, std::memory_order_acq_rel, std::memory_order_relaxed))
            break;
    }
    MvRingItem &it = g_mvRing[w & (kMvRingSize - 1)];
    it.ev = static_cast<uint16_t>(ev);
    it.nm = nm;
    it.obj = obj;
    it.ready.store(1, std::memory_order_release);
}

bool db_sig_ok(const uint8_t *p)
{
    __try
    {
        return std::memcmp(p, kAkPostEventSig, sizeof kAkPostEventSig) == 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

uint32_t db_post_event_detour(uint32_t in_eventID, uint64_t in_gameObjectID, uint32_t in_uFlags, void *in_pfnCallback,
                              void *in_pCookie, void *in_pCustomParam, uint32_t in_PlayingID)
{
    uint32_t ret = reinterpret_cast<AkPostEventFn>(g_dbTramp)(in_eventID, in_gameObjectID, in_uFlags, in_pfnCallback,
                                                              in_pCookie, in_pCustomParam, in_PlayingID);
    if (t_dbInMirror || g_dbShuttingDown.load(std::memory_order_acquire) || ret == 0)
        return ret;
    vo_note_post(in_eventID, in_gameObjectID);

    const int idx = db_find_ev(in_eventID);
    if (idx < 0)
    {
        mv_note_post(in_eventID, in_gameObjectID);
        return ret;
    }

    const uint8_t kind = kDbEvs[idx].kind;
    if (kind == 1 && !g_dbAllowDetArt.load(std::memory_order_relaxed))
        return ret;
    if (kind == 2 && !g_dbAllowDetAnom.load(std::memory_order_relaxed))
        return ret;
    if ((kind == 3 || kind == 4) && !g_dbAllowGuitar.load(std::memory_order_relaxed))
        return ret;
    if (kind == 5 && !g_dbAllowArtInspect.load(std::memory_order_relaxed))
        return ret;

    const int bi = g_dbAkIdx.load(std::memory_order_acquire);
    const DbAkSnap &snap = g_dbAkBuf[bi];
    const int akN = std::clamp(snap.n, 0, kDbMaxAkObjs);
    bool objMatch = false;
    for (int i = 0; i < akN; ++i)
    {
        if (snap.ids[i] == in_gameObjectID)
        {
            objMatch = true;
            break;
        }
    }
    if (kind == 1)
    {
        if (!g_dbLocalDetOn.load(std::memory_order_relaxed))
            return ret;
        if (!objMatch && akN > 0)
            return ret;
    }
    else if (kind == 2)
    {
        if (!objMatch && !(g_dbLocalDetOn.load(std::memory_order_relaxed) && akN == 0))
            return ret;
    }
    else if (kind == 5)
    {
        const bool isInspInOut = (idx == kDbArtInspectInIdx || idx == kDbArtInspectOutIdx);
        if (isInspInOut)
        {
            if (!g_dbHasLocalPawn.load(std::memory_order_relaxed))
                return ret;
        }
        else
        {
            if (!objMatch && !g_dbLocalArtInspectOn.load(std::memory_order_relaxed) &&
                !g_dbLocalDetOn.load(std::memory_order_relaxed))
                return ret;
        }
    }
    else
    {
        // Guitar events: strict local AkComponent* match guarantees zero NPC campfire double-play.
        if (!objMatch)
            return ret;
    }

    if (kind == 1 || kind == 2)
    {
        const uint64_t nowMs = GetTickCount64();
        uint64_t prev = g_dbLastDetMs.load(std::memory_order_relaxed);
        if (nowMs - prev < 125)
            return ret; // 8 Hz max for detector beeps
        if (!g_dbLastDetMs.compare_exchange_strong(prev, nowMs, std::memory_order_relaxed))
            return ret;
    }

    uint32_t w = g_dbRingWrite.load(std::memory_order_relaxed);
    for (;;)
    {
        if (w - g_dbRingRead.load(std::memory_order_acquire) >= kDbRingSize)
        {
            g_dbDropCount.fetch_add(1, std::memory_order_relaxed);
            return ret;
        }
        if (g_dbRingWrite.compare_exchange_weak(w, w + 1, std::memory_order_acq_rel, std::memory_order_relaxed))
            break;
    }
    const uint32_t slot = w & (kDbRingSize - 1);
    uint32_t seq = g_dbTxSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    if (seq == 0)
        seq = g_dbTxSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    g_dbRing[slot].idx = static_cast<uint16_t>(idx);
    g_dbRing[slot].ready.store(seq, std::memory_order_release);
    return ret;
}

bool db_install()
{
    if (g_dbDet)
        return true;
    if (g_dbTried)
        return false;
    g_dbTried = true;
    HMODULE mod = GetModuleHandleW(nullptr);
    if (!mod)
        return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(mod);
    uintptr_t target = 0;
    const char *src = "export";
    if (FARPROC fp = GetProcAddress(mod, kAkPostEventExport))
    {
        target = reinterpret_cast<uintptr_t>(fp);
    }
    else if (db_sig_ok(reinterpret_cast<const uint8_t *>(base + kAkPostEventRva)))
    {
        target = base + kAkPostEventRva;
        src = "rva";
    }
    if (!target)
    {
        x0::log(x0::LogLevel::Warn, "audio.hook ok=0 why=target_not_found fn=AK::SoundEngine::PostEvent rva=0x271aed0");
        return false;
    }
    g_dbShuttingDown.store(false, std::memory_order_release);
    g_dbDet = new x0::hot::Detour(target, reinterpret_cast<uint64_t>(&db_post_event_detour), &g_dbTramp);
    if (!g_dbDet->hook())
    {
        delete g_dbDet;
        g_dbDet = nullptr;
        g_dbTramp = 0;
        x0::log(x0::LogLevel::Warn,
                fmt("audio.hook ok=0 why=detour_failed fn=AK::SoundEngine::PostEvent src=%s rva=0x%llx", src,
                    static_cast<unsigned long long>(target - base)));
        return false;
    }
    x0::hot::on_shutdown([] { g_dbShuttingDown.store(true, std::memory_order_release); });
    LOG(fmt("audio.hook ok=1 fn=AK::SoundEngine::PostEvent src=%s rva=0x%llx events=%u det=6 guitar=43 art=4", src,
            static_cast<unsigned long long>(target - base), static_cast<unsigned>(kDbEvCount)));
    return true;
}

struct DbTxEnt
{
    uint16_t idx = 0;
    uint32_t seq = 0;
    double at = 0;
};
struct DbRxView
{
    uint32_t lastSeq = 0;
    double rxAt = -100;
    int lastSess = -1;
    uint64_t lastSnapSeq = 0;
};
struct DbState
{
    double akAt = -100;
    uint64_t akPawn = 0;
    std::vector<DbTxEnt> txQ;
    std::array<DbRxView, x0::kMaxClients> rx{};
    std::array<Ref, kDbEvCount> assets{};
    std::array<bool, kDbEvCount> miss{};
    uint64_t worldEpoch = 0;
    bool preloadActive = false;
    bool preloadDone = false;
    uint16_t preloadCursor = kDbGuitarFirst;
    double preloadNextAt = 0;
    int preloadLoaded = 0;
    int latUid = 0;
    int detTx = 0, detRx = 0, anomTx = 0, anomRx = 0, gitTx = 0, gitRx = 0, artTx = 0, artRx = 0, noAsset = 0,
        dropped = 0;
    double logAt = 0;
};
DbState g_db;

void db_refresh_local_ak(double now)
{
    const bool allowArt = x0::fi("padetbeep", 1) == 1;
    const bool allowAnom = x0::fi("padetanombeep", 1) == 1;
    const bool allowGit = x0::fi("paguitar", 1) == 1;
    const bool allowArtInsp = x0::fi("paartaudio", 1) == 1;
    g_dbAllowDetArt.store(allowArt, std::memory_order_relaxed);
    g_dbAllowDetAnom.store(allowAnom, std::memory_order_relaxed);
    g_dbAllowGuitar.store(allowGit, std::memory_order_relaxed);
    g_dbAllowArtInspect.store(allowArtInsp, std::memory_order_relaxed);

    Ref lp = local_pawn();
    const uint64_t pa = valid(lp) ? lp.address() : 0;
    g_dbHasLocalPawn.store(pa != 0, std::memory_order_relaxed);
    if (pa == g_db.akPawn && now - g_db.akAt < 0.25)
        return;
    g_db.akPawn = pa;
    g_db.akAt = now;

    const int next = 1 - g_dbAkIdx.load(std::memory_order_relaxed);
    DbAkSnap &dst = g_dbAkBuf[next];
    dst.n = 0;

    bool detOn = false;
    if (valid(lp))
    {
        if (!bcall(lp, L"IsDetectorInHands", detOn))
            detOn = false;
        auto add_id = [&](uint64_t id) {
            if (!id || dst.n >= kDbMaxAkObjs)
                return;
            for (int i = 0; i < dst.n; ++i)
                if (dst.ids[i] == id)
                    return;
            dst.ids[dst.n++] = id;
        };
        auto add_comps = [&](const Ref &actor) {
            if (!valid(actor) || dst.n >= kDbMaxAkObjs)
                return;
            for (const Ref &ak : comps(actor, L"/Script/AkAudio.AkComponent"))
                if (valid(ak))
                    add_id(ak.address());
        };
        add_comps(lp);
        Call ga(lp, L"GetAttachedActors");
        ga.b(L"bResetArray", true);
        if (ga.run())
        {
            for (const Ref &act : ga.rarr(L"OutActors"))
                if (valid(act))
                    add_comps(act);
        }
        for (const Ref &cac : comps(lp, L"/Script/Engine.ChildActorComponent"))
        {
            if (!valid(cac))
                continue;
            Ref ca = pref(cac, "ChildActor");
            if (valid(ca))
                add_comps(ca);
        }
    }
    g_dbLocalDetOn.store(detOn, std::memory_order_relaxed);
    g_dbAkIdx.store(next, std::memory_order_release);
}

void db_drain_tx(double now)
{
    for (uint32_t steps = 0; steps < kDbRingSize; ++steps)
    {
        const uint32_t r = g_dbRingRead.load(std::memory_order_relaxed);
        const uint32_t slot = r & (kDbRingSize - 1);
        const uint32_t seq = g_dbRing[slot].ready.load(std::memory_order_acquire);
        if (seq == 0)
            break;
        const uint16_t idx = g_dbRing[slot].idx;
        g_dbRing[slot].ready.store(0, std::memory_order_release);
        g_dbRingRead.store(r + 1, std::memory_order_release);
        if (idx >= kDbEvCount)
            continue;
        g_db.txQ.push_back(DbTxEnt{idx, seq, now});
        const uint8_t kind = kDbEvs[idx].kind;
        if (kind == 1)
            g_db.detTx++;
        else if (kind == 2)
            g_db.anomTx++;
        else if (kind == 5)
            g_db.artTx++;
        else
            g_db.gitTx++;
    }
    std::vector<DbTxEnt> keep;
    for (const auto &e : g_db.txQ)
        if (now - e.at < 0.6)
            keep.push_back(e);
    while (keep.size() > 8)
        keep.erase(keep.begin());
    g_db.txQ.swap(keep);
}

Ref db_load_ev(uint16_t idx)
{
    if (idx >= kDbEvCount)
        return Ref{};
    if (valid(g_db.assets[idx]))
        return g_db.assets[idx];
    if (g_db.miss[idx])
        return Ref{};
    const wchar_t *path = kDbEvs[idx].assetPath;
    Ref a = x0::find_path(path);
    if (!valid(a))
    {
        uint64_t p = s2x_load_asset(path);
        if (p)
            a = Ref::addr(p);
    }
    if (valid(a))
        g_db.assets[idx] = a;
    else
        g_db.miss[idx] = true;
    return a;
}

void db_start_guitar_preload()
{
    if (g_db.preloadActive)
        return;
    if (g_db.preloadDone)
    {
        bool allOk = true;
        for (uint16_t i = kDbGuitarFirst; i < kDbGuitarEnd; ++i)
        {
            if (!valid(g_db.assets[i]) && !g_db.miss[i])
            {
                allOk = false;
                break;
            }
        }
        if (allOk)
            return;
        g_db.preloadDone = false;
    }
    g_db.preloadActive = true;
    g_db.preloadCursor = kDbGuitarFirst;
    g_db.preloadNextAt = 0;
    g_db.preloadLoaded = 0;
}

void db_preload_step(double now)
{
    if (!g_db.preloadActive || now < g_db.preloadNextAt)
        return;
    g_db.preloadNextAt = now + 0.08; // ~3 events per 80 ms => 43 guitar events in ~1.2-1.5 s
    int loadedThisStep = 0;
    while (g_db.preloadCursor < kDbGuitarEnd && loadedThisStep < 3)
    {
        const uint16_t idx = g_db.preloadCursor++;
        if (valid(g_db.assets[idx]))
        {
            g_db.preloadLoaded++;
            continue;
        }
        if (g_db.miss[idx])
            continue;
        Ref ev = db_load_ev(idx);
        if (valid(ev))
            g_db.preloadLoaded++;
        ++loadedThisStep;
    }
    if (g_db.preloadCursor >= kDbGuitarEnd)
    {
        g_db.preloadActive = false;
        g_db.preloadDone = true;
        LOG(fmt("audio.guitar_preload ok=1 loaded=%d total=43", g_db.preloadLoaded));
    }
}

void db_play_remote(int v, uint16_t idx)
{
    if (idx >= kDbEvCount)
        return;
    const uint8_t kind = kDbEvs[idx].kind;
    if (kind == 1 && x0::fi("padetbeep", 1) != 1)
        return;
    if (kind == 2 && x0::fi("padetanombeep", 1) != 1)
        return;
    if ((kind == 3 || kind == 4) && x0::fi("paguitar", 1) != 1)
        return;
    if (kind == 5 && x0::fi("paartaudio", 1) != 1)
        return;

    if (kind == 3 || kind == 4)
    {
        if (idx == kDbGuitarTakeIdx || idx == kDbGuitarSitIdx || !g_db.preloadDone)
            db_start_guitar_preload();
    }

    Ref pup = m01::puppet(v);
    Ref ctx = valid(pup) ? pup : local_pawn();
    if (!valid(ctx))
        return;

    Vec3 L{};
    Rot R{};
    bool gotPos = false;
    const bool spatial = (kind == 1 || kind == 2 || kind == 5);
    if (valid(pup))
    {
        if (spatial)
        {
            Ref mesh = pref(pup, "Mesh");
            if (valid(mesh))
            {
                std::string sock = FS(kind == 5 ? "paartsock" : "padetsock");
                if (sock.empty() || sock == "nil")
                    sock = "jnt_item";
                std::wstring ws = W(sock);
                Call ex(mesh, L"DoesSocketExist");
                ex.n(L"InSocketName", ws.c_str());
                if (ex.run() && ex.rb())
                {
                    Call sl(mesh, L"GetSocketLocation");
                    sl.n(L"InSocketName", ws.c_str());
                    if (sl.run() && sl.rv(L))
                        gotPos = true;
                }
            }
        }
        if (!gotPos && loc(pup, L))
        {
            if (spatial)
                L.z += 40.0;
            gotPos = true;
        }
        rot(pup, R);
    }
    if (!gotPos)
    {
        const x0::Snap &sn = x0::remote(v);
        if (!sn.ok || !sn.has_pos)
            return;
        L = Vec3{sn.x, sn.y, sn.z + (spatial ? 40.0 : 0.0)};
        R = Rot{0.0, sn.yaw, 0.0};
        gotPos = true;
    }

    bool atten = false;
    float detVol = 0.65f;
    if (spatial)
    {
        Vec3 myPos{};
        if (loc(local_pawn(), myPos))
        {
            const double dx = L.x - myPos.x;
            const double dy = L.y - myPos.y;
            const double dz = L.z - myPos.z;
            const double dist_cm = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist_cm > 1800.0)
            {
                g_db.dropped++;
                return;
            }
            const double baseVol = (kind == 5) ? 0.85 : 0.65;
            const double t = std::clamp((dist_cm - 150.0) / 1650.0, 0.0, 1.0);
            detVol = static_cast<float>(baseVol * (1.0 - t) * (1.0 - t));
            atten = true;
        }
    }

    Ref ev = db_load_ev(idx);
    Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
    if (!valid(ev))
    {
        g_db.noAsset++;
        return;
    }
    if (!valid(ak))
        return;
    struct MirrorGuard
    {
        MirrorGuard()
        {
            t_dbInMirror = true;
        }
        ~MirrorGuard()
        {
            t_dbInMirror = false;
        }
    } mg;
    bool played = false;
    if (atten)
    {
        Call sp(ak, L"SpawnAkComponentAtLocation");
        sp.o(L"WorldContextObject", ctx)
            .o(L"AkEvent", ev)
            .v(L"Location", L)
            .r(L"Orientation", R)
            .b(L"AutoPost", false)
            .b(L"AutoDestroy", true);
        Ref c = sp.run() ? sp.ro() : Ref{};
        if (valid(c))
        {
            Call(c, L"SetOutputBusVolume").f(L"BusVolume", detVol).run();
            g_db.latUid = g_db.latUid % 1000000 + 1;
            struct
            {
                int32_t linkage;
                int32_t uuid;
                uint32_t fnIdx;
                uint32_t fnNum;
                uint64_t target;
            } li{-1, 148000000 + g_db.latUid, 0, 0, c.address()};
            Call pe(c, L"PostAkEventAndWaitForEnd");
            pe.o(L"AkEvent", ev).raw(L"LatentInfo", &li, static_cast<int>(sizeof li));
            pe.run();
            played = true;
        }
    }
    if (!played)
    {
        Call(ak, L"PostEventAtLocation")
            .o(L"AkEvent", ev)
            .v(L"Location", L)
            .r(L"Orientation", R)
            .o(L"WorldContextObject", ctx)
            .run();
    }
    if (kind == 1)
        g_db.detRx++;
    else if (kind == 2)
        g_db.anomRx++;
    else if (kind == 5)
        g_db.artRx++;
    else
        g_db.gitRx++;
}

void db_rx_tick(double now)
{
    const uint64_t ep = x0::local_world_epoch();
    if (ep && g_db.worldEpoch && ep != g_db.worldEpoch)
    {
        g_db.miss.fill(false);
        g_db.preloadActive = false;
        g_db.preloadDone = false;
    }
    if (ep)
        g_db.worldEpoch = ep;

    const int nv = std::clamp(x0::views(), 1, x0::kMaxClients);
    for (int v = 0; v < nv; ++v)
    {
        DbRxView &rv = g_db.rx[v];
        const int sess = x0::peer(v).sessions;
        if (sess != rv.lastSess)
        {
            rv.lastSess = sess;
            rv.lastSeq = 0;
            rv.lastSnapSeq = 0;
        }
        const uint64_t snapSeq = x0::remote(v).seq;
        if (snapSeq != 0 && snapSeq == rv.lastSnapSeq)
            continue;
        rv.lastSnapSeq = snapSeq;

        std::string part;
        if (!x0::rpart("DB", part, v) || part.empty())
            continue;

        size_t pos = 0;
        while (pos < part.size())
        {
            size_t semi = part.find(';', pos);
            std::string_view tok = (semi == std::string::npos) ? std::string_view(part).substr(pos)
                                                               : std::string_view(part).substr(pos, semi - pos);
            pos = (semi == std::string::npos) ? part.size() : semi + 1;
            size_t comma = tok.find(',');
            if (comma == std::string_view::npos || comma == 0 || comma + 1 >= tok.size())
                continue;
            uint32_t idx = 0, seq = 0;
            bool ok = true;
            for (size_t i = 0; i < comma; ++i)
            {
                if (tok[i] < '0' || tok[i] > '9')
                {
                    ok = false;
                    break;
                }
                idx = idx * 10u + static_cast<uint32_t>(tok[i] - '0');
            }
            for (size_t i = comma + 1; ok && i < tok.size(); ++i)
            {
                if (tok[i] < '0' || tok[i] > '9')
                {
                    ok = false;
                    break;
                }
                seq = seq * 10u + static_cast<uint32_t>(tok[i] - '0');
            }
            if (!ok || idx >= kDbEvCount || seq == 0)
                continue;
            if (seq < rv.lastSeq && now - rv.rxAt > 2.0)
                rv.lastSeq = seq - 1;
            if (seq <= rv.lastSeq)
                continue;
            rv.lastSeq = seq;
            rv.rxAt = now;
            db_play_remote(v, static_cast<uint16_t>(idx));
        }
    }
}

// ---- mutant vocal relay, main thread ----
struct MvActor
{
    uint32_t nm = 0;
    std::vector<uint64_t> aks;
    double at = -100;
};
struct MvTx
{
    uint16_t ev = 0;
    uint32_t nm = 0;
    uint32_t seq = 0;
    double at = 0;
};
struct MvRxView
{
    uint32_t lastSeq = 0;
    double rxAt = -100;
    int lastSess = -1;
    uint64_t lastSnapSeq = 0;
};
struct MvState
{
    double akAt = -100, logAt = 0;
    std::unordered_map<uint64_t, MvActor> actors;
    std::vector<MvTx> txQ;
    uint32_t txSeq = 0;
    s2m_audio_logic::MvGate gate{256};
    std::array<MvRxView, x0::kMaxClients> rx{};
    std::array<Ref, s2m_audio_logic::kMvEvCount> assets{};
    std::array<bool, s2m_audio_logic::kMvEvCount> miss{};
    uint64_t worldEpoch = 0;
    int nActors = 0, nAk = 0;
    int tx = 0, gated = 0, unk = 0, rxN = 0, played = 0, dup = 0, noTgt = 0, tooFar = 0, noAsset = 0;
    int unkLogged = 0, otherLogged = 0;
    std::array<int, s2m_audio_logic::kMvClassCount> clsTx{}, clsRx{};
};
MvState g_mv;

bool mv_log_due(int n)
{
    return n <= 20 || n % 25 == 0;
}

// Host: the AkComponents of the mutants near a remote player, keyed to the actor's name id.
void mv_refresh_ak(double now)
{
    if (now - g_mv.akAt < 0.5)
        return;
    g_mv.akAt = now;
    const int next = 1 - g_mvAkIdx.load(std::memory_order_relaxed);
    MvAkSnap &dst = g_mvAkBuf[next];
    dst.n = 0;
    std::vector<std::pair<double, Ref>> cands;
    std::vector<const x0::Snap *> rs;
    for (int v = 0; v < x0::views(); ++v)
    {
        const x0::Snap &r = x0::remote(v);
        if (r.ok && r.has_pos)
            rs.push_back(&r);
    }
    if (!rs.empty())
    {
        const double R = x0::fd("wsr", 11000.0);
        const double R2 = R * R;
        for (const Ref &o : x0::all_of(L"Pawn"))
        {
            if (!valid(o))
                continue;
            const std::string name = x0::obj_name(o);
            if (!nola::archetype::is_mutant_class(name) || s2m_audio_logic::mv_actor_nm(name) == 0)
                continue;
            Vec3 q{};
            if (!loc(o, q))
                continue;
            double best = R2 + 1.0;
            for (const x0::Snap *r : rs)
                best = std::min(best, (q.x - r->x) * (q.x - r->x) + (q.y - r->y) * (q.y - r->y));
            if (best <= R2)
                cands.emplace_back(best, o);
        }
        std::sort(cands.begin(), cands.end(),
                  [](const std::pair<double, Ref> &a, const std::pair<double, Ref> &b) { return a.first < b.first; });
        if (cands.size() > kMvMaxActors)
            cands.resize(kMvMaxActors);
    }
    std::unordered_set<uint64_t> live;
    for (const auto &c : cands)
    {
        const Ref &o = c.second;
        const uint32_t nm = s2m_audio_logic::mv_actor_nm(x0::obj_name(o));
        MvActor &a = g_mv.actors[o.address()];
        if (a.nm != nm || now - a.at > 3.0)
        {
            a.nm = nm;
            a.at = now;
            a.aks.clear();
            for (const Ref &ak : comps(o, L"/Script/AkAudio.AkComponent"))
                if (valid(ak))
                    a.aks.push_back(ak.address());
        }
        live.insert(o.address());
        for (uint64_t ak : a.aks)
            if (dst.n < kMvMaxAk)
            {
                dst.ak[dst.n] = ak;
                dst.nm[dst.n] = nm;
                ++dst.n;
            }
    }
    for (auto it = g_mv.actors.begin(); it != g_mv.actors.end();)
        it = live.count(it->first) ? std::next(it) : g_mv.actors.erase(it);
    g_mv.nActors = static_cast<int>(cands.size());
    g_mv.nAk = dst.n;
    g_mvAkIdx.store(next, std::memory_order_release);
}

void mv_drain_tx(double now)
{
    using namespace s2m_audio_logic;
    for (uint32_t steps = 0; steps < kMvRingSize; ++steps)
    {
        const uint32_t r = g_mvRingRead.load(std::memory_order_relaxed);
        MvRingItem &it = g_mvRing[r & (kMvRingSize - 1)];
        if (it.ready.load(std::memory_order_acquire) == 0)
            break;
        const uint16_t ev = it.ev;
        const uint32_t nm = it.nm;
        const uint64_t obj = it.obj;
        it.ready.store(0, std::memory_order_release);
        g_mvRingRead.store(r + 1, std::memory_order_release);
        if (ev >= kMvEvCount)
            continue;
        if (nm == 0)
        {
            // Posted by something that is not a known mutant component (a temporary component or an
            // attached actor): the log shows which object to map next.
            g_mv.unk++;
            if (mv_log_due(++g_mv.unkLogged))
                LOG(fmt("audio.mv_unk ev=%s obj=0x%llx n=%d", kMvEvs[ev].name, static_cast<unsigned long long>(obj),
                        g_mv.unkLogged));
            continue;
        }
        if (!g_mv.gate.allow(nm, ev, now))
        {
            g_mv.gated++;
            continue;
        }
        if (++g_mv.txSeq == 0)
            g_mv.txSeq = 1;
        g_mv.txQ.push_back(MvTx{ev, nm, g_mv.txSeq, now});
        g_mv.tx++;
        const int cn = ++g_mv.clsTx[kMvEvs[ev].cls];
        if (mv_log_due(cn))
            LOG(fmt("audio.mv_tx class=%s ev=%s nm=%u n=%d", kMvClassName[kMvEvs[ev].cls], kMvEvs[ev].name, nm, cn));
    }
    std::vector<MvTx> keep;
    for (const MvTx &e : g_mv.txQ)
        if (now - e.at < kMvKeepS)
            keep.push_back(e);
    while (keep.size() > kMvWireMax)
        keep.erase(keep.begin());
    g_mv.txQ.swap(keep);
}

Ref mv_load_ev(uint16_t ev)
{
    using namespace s2m_audio_logic;
    if (ev >= kMvEvCount)
        return Ref{};
    if (valid(g_mv.assets[ev]))
        return g_mv.assets[ev];
    if (g_mv.miss[ev])
        return Ref{};
    const MvEvRow &row = kMvEvs[ev];
    const std::string pfx = "/Game/_STALKER2/Audio/WwiseAudio/Events/Mutants/";
    Ref a;
    const char *how = "path";
    for (const std::string &folder : mv_folders(row.mutant))
    {
        const std::wstring p = W(pfx + folder + "/" + row.name + "." + row.name);
        a = x0::find_path(p.c_str());
        if (!valid(a))
        {
            const uint64_t q = s2x_load_asset(p.c_str());
            if (q)
                a = Ref::addr(q);
        }
        if (valid(a))
            break;
    }
    if (!valid(a))
    {
        how = "scan";
        for (const Ref &o : x0::all_of(L"AkAudioEvent", 2))
            if (valid(o) && x0::obj_name(o) == row.name)
            {
                a = o;
                break;
            }
    }
    if (valid(a))
        g_mv.assets[ev] = a;
    else
    {
        g_mv.miss[ev] = true;
        how = "none";
    }
    LOG(fmt("audio.mv_asset ev=%s ok=%d how=%s", row.name, valid(a) ? 1 : 0, how));
    return a;
}

void mv_play_remote(uint16_t ev, uint32_t nm)
{
    using namespace s2m_audio_logic;
    const MvEvRow &row = kMvEvs[ev];
    if (mv_native_heard(g_mvNativeMs[ev].load(std::memory_order_relaxed), GetTickCount64()))
    {
        g_mv.dup++;
        return;
    }
    uint64_t wa = 0, ma = 0, aa = 0;
    try
    {
        aa = s2nat::actor(std::to_string(nm), wa, ma);
    }
    catch (...)
    {
        aa = 0;
    }
    const Ref actor = aa ? Ref::addr(aa) : Ref{};
    Vec3 L{};
    if (!valid(actor) || !loc(actor, L))
    {
        g_mv.noTgt++;
        return;
    }
    const Ref lp = local_pawn();
    Vec3 me{};
    if (loc(lp, me))
    {
        const double dx = L.x - me.x, dy = L.y - me.y, dz = L.z - me.z;
        if (std::sqrt(dx * dx + dy * dy + dz * dz) > kMvMaxDistCm)
        {
            g_mv.tooFar++;
            return;
        }
    }
    const Ref evAsset = mv_load_ev(ev);
    if (!valid(evAsset))
    {
        g_mv.noAsset++;
        return;
    }
    const Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
    if (!valid(ak))
        return;
    Rot R{};
    rot(actor, R);
    struct MirrorGuard
    {
        MirrorGuard()
        {
            t_dbInMirror = true;
        }
        ~MirrorGuard()
        {
            t_dbInMirror = false;
        }
    } mg;
    Call(ak, L"PostEventAtLocation")
        .o(L"AkEvent", evAsset)
        .v(L"Location", L)
        .r(L"Orientation", R)
        .o(L"WorldContextObject", valid(lp) ? lp : actor)
        .run();
    g_mv.played++;
    const int cn = ++g_mv.clsRx[row.cls];
    if (mv_log_due(cn))
        LOG(fmt("audio.mv_rx class=%s ev=%s nm=%u n=%d", kMvClassName[row.cls], row.name, nm, cn));
}

void mv_rx_tick(double now)
{
    using namespace s2m_audio_logic;
    const uint64_t ep = x0::local_world_epoch();
    if (ep && g_mv.worldEpoch && ep != g_mv.worldEpoch)
    {
        g_mv.assets.fill(Ref{});
        g_mv.miss.fill(false);
    }
    if (ep)
        g_mv.worldEpoch = ep;
    const int nv = std::clamp(x0::views(), 1, x0::kMaxClients);
    for (int v = 0; v < nv; ++v)
    {
        MvRxView &rv = g_mv.rx[v];
        const int sess = x0::peer(v).sessions;
        if (sess != rv.lastSess)
        {
            rv.lastSess = sess;
            rv.lastSeq = 0;
            rv.lastSnapSeq = 0;
        }
        const uint64_t snapSeq = x0::remote(v).seq;
        if (snapSeq != 0 && snapSeq == rv.lastSnapSeq)
            continue;
        rv.lastSnapSeq = snapSeq;
        std::string part;
        if (!x0::rpart("NV", part, v) || part.empty())
            continue;
        size_t pos = 0;
        while (pos < part.size())
        {
            const size_t semi = part.find(';', pos);
            const std::string_view tok = (semi == std::string::npos) ? std::string_view(part).substr(pos)
                                                                     : std::string_view(part).substr(pos, semi - pos);
            pos = (semi == std::string::npos) ? part.size() : semi + 1;
            MvWire w;
            if (!mv_decode(tok, w) || !mv_seq_accept(rv.lastSeq, rv.rxAt, w.seq, now))
                continue;
            g_mv.rxN++;
            mv_play_remote(w.ev, w.nm);
        }
    }
}

void mv_frame(double now, bool on)
{
    const int role = !on ? 0 : (x0::is_host() ? 1 : (x0::is_client() ? 2 : 0));
    const int prev = g_mvRole.exchange(role, std::memory_order_relaxed);
    if (role != prev)
    {
        g_mv.txQ.clear();
        g_mv.gate.clear();
        g_mv.actors.clear();
        g_mvAkBuf[0].n = g_mvAkBuf[1].n = 0;
    }
    if (role == 1)
    {
        mv_refresh_ak(now);
        mv_drain_tx(now);
    }
    else if (role == 2)
        mv_rx_tick(now);
}

void mv_log_10s()
{
    const int role = g_mvRole.load(std::memory_order_relaxed);
    if (role == 0)
        return;
    const uint32_t drop = g_mvRingDrop.exchange(0, std::memory_order_relaxed);
    const uint32_t other = g_mvOtherN.exchange(0, std::memory_order_relaxed);
    if (other)
    {
        std::vector<uint32_t> ids;
        for (auto &slot : g_mvOtherIds)
            if (const uint32_t id = slot.exchange(0, std::memory_order_relaxed))
                ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        std::string s;
        for (uint32_t id : ids)
            s += (s.empty() ? "" : ",") + fmt("0x%08x", id);
        if (mv_log_due(++g_mv.otherLogged))
            LOG(fmt("audio.mv_other n=%u ids=%s", other, s.c_str()));
    }
    if (g_mv.tx || g_mv.gated || g_mv.unk || drop || g_mv.rxN || g_mv.played || g_mv.dup || g_mv.noTgt || g_mv.tooFar ||
        g_mv.noAsset)
    {
        const auto &c = role == 1 ? g_mv.clsTx : g_mv.clsRx;
        LOG(fmt("audio.mv_stat10 role=%s tx=%d gated=%d unk=%d ring_drop=%u rx=%d played=%d dup=%d no_tgt=%d far=%d "
                "no_asset=%d roar=%d scream=%d howl=%d growl=%d bark=%d actors=%d ak=%d",
                role == 1 ? "host" : "client", g_mv.tx, g_mv.gated, g_mv.unk, drop, g_mv.rxN, g_mv.played, g_mv.dup,
                g_mv.noTgt, g_mv.tooFar, g_mv.noAsset, c[s2m_audio_logic::kMvRoar], c[s2m_audio_logic::kMvScream],
                c[s2m_audio_logic::kMvHowl], c[s2m_audio_logic::kMvGrowl], c[s2m_audio_logic::kMvBark], g_mv.nActors,
                g_mv.nAk));
        g_mv.tx = g_mv.gated = g_mv.unk = g_mv.rxN = g_mv.played = g_mv.dup = g_mv.noTgt = g_mv.tooFar = g_mv.noAsset =
            0;
    }
}
} // namespace

namespace s2m_audio
{
void db_note_local_det(bool on)
{
    g_dbLocalDetOn.store(on, std::memory_order_relaxed);
}

void db_note_local_art_inspect(bool on)
{
    g_dbLocalArtInspectOn.store(on, std::memory_order_relaxed);
}

std::string out_mv()
{
    if (g_mvRole.load(std::memory_order_relaxed) != 1 || g_mv.txQ.empty())
        return "";
    const double now = x0::now();
    std::string s;
    for (const MvTx &e : g_mv.txQ)
        if (now - e.at < s2m_audio_logic::kMvKeepS)
            s2m_audio_logic::mv_encode(s, s2m_audio_logic::MvWire{e.ev, e.nm, e.seq});
    return s.empty() ? s : "#NV:" + s;
}

std::string out_db()
{
    const double now = x0::now();
    if (g_db.txQ.empty())
        return "";
    std::string s = "#DB:";
    bool any = false;
    for (const auto &e : g_db.txQ)
    {
        if (now - e.at >= 0.6)
            continue;
        if (any)
            s.push_back(';');
        s += std::to_string(e.idx) + "," + std::to_string(e.seq);
        any = true;
    }
    return any ? s : std::string();
}

void db_frame()
{
    const bool anyOn = (x0::fi("padetbeep", 1) == 1) || (x0::fi("padetanombeep", 1) == 1) ||
                       (x0::fi("paguitar", 1) == 1) || (x0::fi("paartaudio", 1) == 1);
    const bool mvOn = x0::fi("pamvoice", 1) == 1;
    if (!anyOn)
    {
        g_dbAllowDetArt.store(false, std::memory_order_relaxed);
        g_dbAllowDetAnom.store(false, std::memory_order_relaxed);
        g_dbAllowGuitar.store(false, std::memory_order_relaxed);
        g_dbAllowArtInspect.store(false, std::memory_order_relaxed);
        g_dbHasLocalPawn.store(false, std::memory_order_relaxed);
        if (!mvOn)
        {
            g_mvRole.store(0, std::memory_order_relaxed);
            return;
        }
    }
    if (!g_dbDet && !g_dbTried)
        db_install();
    const double now = x0::now();
    if (anyOn)
    {
        db_refresh_local_ak(now);
        db_drain_tx(now);
        db_preload_step(now);
        db_rx_tick(now);
    }
    mv_frame(now, mvOn);
}

void db_log_10s(double now)
{
    if (g_db.logAt == 0)
        g_db.logAt = now;
    if (now - g_db.logAt < 10.0)
        return;
    mv_log_10s();
    if (g_voTap.load(std::memory_order_relaxed))
    {
        const uint64_t w = g_voW.load(std::memory_order_relaxed);
        if (w != g_voLogW)
        {
            LOG(fmt("audio.vo_tap hook=%d posts=%llu", (g_dbDet && g_dbDet->isHooked()) ? 1 : 0,
                    static_cast<unsigned long long>(w - g_voLogW)));
            g_voLogW = w;
        }
    }
    const uint32_t drops = g_dbDropCount.exchange(0, std::memory_order_relaxed);
    if (g_db.detTx || g_db.detRx || g_db.anomTx || g_db.anomRx || g_db.gitTx || g_db.gitRx || g_db.artTx ||
        g_db.artRx || g_db.noAsset || g_db.dropped || drops)
    {
        const int akN = g_dbAkBuf[g_dbAkIdx.load(std::memory_order_acquire)].n;
        LOG(fmt("audio.stat10 hook=%d det_tx=%d det_rx=%d anom_tx=%d anom_rx=%d guitar_tx=%d guitar_rx=%d art_tx=%d "
                "art_rx=%d preload=%d preload_total=43 miss=%d drop=%u far_drop=%d ak=%d",
                (g_dbDet && g_dbDet->isHooked()) ? 1 : 0, g_db.detTx, g_db.detRx, g_db.anomTx, g_db.anomRx, g_db.gitTx,
                g_db.gitRx, g_db.artTx, g_db.artRx, g_db.preloadLoaded, g_db.noAsset, drops, g_db.dropped, akN));
        g_db.detTx = g_db.detRx = g_db.anomTx = g_db.anomRx = g_db.gitTx = g_db.gitRx = g_db.artTx = g_db.artRx =
            g_db.noAsset = g_db.dropped = 0;
    }
    g_db.logAt = now;
}
} // namespace s2m_audio

// Spoken-line tap for the mirrored NPC voice (declared again in s2m_wshot.cpp, which carries offline stubs).
// Main thread only. `on` arms the ring; arming also makes sure the Wwise post detour is installed.
extern "C" void s2m_audio_vo_tap(int on)
{
    const bool was = g_voTap.exchange(on != 0, std::memory_order_relaxed);
    if (on && !was)
        db_install();
}

// Brackets the calls that post a mirrored line, so NOLA's own post is not mistaken for the game's.
extern "C" void s2m_audio_vo_mirror(int on)
{
    t_voMirror = on != 0;
}

// Next post at `*cursor` (start with 0; a cursor that fell a full ring behind jumps ahead). Returns 1 and fills
// the outputs, or 0 when drained. `at` is a GetTickCount64 tick.
extern "C" int s2m_audio_vo_next(uint64_t *cursor, uint32_t *id, uint64_t *obj, uint64_t *at)
{
    const uint64_t w = g_voW.load(std::memory_order_acquire);
    if (*cursor + kVoRing < w)
        *cursor = w - kVoRing;
    while (*cursor < w)
    {
        const VoSlot &s = g_voRing[*cursor % kVoRing];
        const uint64_t want = *cursor + 1;
        ++*cursor;
        if (s.stamp.load(std::memory_order_acquire) != want)
            continue;
        const uint32_t i = s.id.load(std::memory_order_relaxed);
        const uint64_t o = s.obj.load(std::memory_order_relaxed), a = s.at.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (s.stamp.load(std::memory_order_relaxed) != want)
            continue;
        *id = i;
        *obj = o;
        *at = a;
        return 1;
    }
    return 0;
}
