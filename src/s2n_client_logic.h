#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>

namespace s2n_cli
{
// A per-actor answer that is costly to look up, probed once per actor object. An entry is reused only while
// `fresh(stamp)` still says the stamped object is the one asked about (a recycled slot at the same address
// is probed again), and the table starts over once it holds `kCap` actors.
template <class Stamp> struct ProbeCache
{
    struct Ent
    {
        Stamp stamp{};
        bool value = false;
    };
    static constexpr size_t kCap = 4096;
    std::unordered_map<uintptr_t, Ent> m;

    template <class Fresh, class Mk, class Probe> bool get(uintptr_t key, Fresh fresh, Mk mk, Probe probe)
    {
        auto it = m.find(key);
        if (it != m.end() && fresh(it->second.stamp))
            return it->second.value;
        if (m.size() >= kCap)
            m.clear();
        Ent &e = m[key];
        e.stamp = mk();
        e.value = probe();
        return e.value;
    }
};

// Self-verifying guard for native AActor spawn-ready bit filtering.
// Fails open automatically if the live local pawn disagrees with the bit offset,
// if the reflected bHidden canary is missing, or if 3 consecutive scans (>= 8 pawns) skip every actor.
struct SpawnWaitGuard
{
    static constexpr int kMinScanFailOpen = 8;
    static constexpr int kStreakFailOpen = 3;

    bool disabled = false;
    bool canaryChecked = false;
    int allSkipStreak = 0;

    void reset() noexcept
    {
        disabled = false;
        canaryChecked = false;
        allSkipStreak = 0;
    }

    bool active(bool flagOn) const noexcept
    {
        return flagOn && !disabled;
    }

    bool should_skip(bool flagOn, bool spawnReadyBit) const noexcept
    {
        return flagOn && !disabled && !spawnReadyBit;
    }

    // Returns true on transition to disabled (caller emits warning once).
    bool check_local_pawn(bool flagOn, bool localPawnSpawnReady) noexcept
    {
        if (!flagOn || disabled)
            return false;
        if (!localPawnSpawnReady)
        {
            disabled = true;
            return true;
        }
        return false;
    }

    // Boot canary on reflected AActor::bHidden offset. Returns true on transition to disabled.
    bool check_bhidden_canary(bool flagOn, int bHiddenOff) noexcept
    {
        if (!flagOn || disabled || canaryChecked)
            return false;
        canaryChecked = true;
        if (bHiddenOff < 0)
        {
            disabled = true;
            return true;
        }
        return false;
    }

    // Returns true on transition to disabled when 3 consecutive scans skip every candidate.
    bool note_scan(bool flagOn, int scanned, int skipped) noexcept
    {
        if (!flagOn || disabled)
            return false;
        if (scanned >= kMinScanFailOpen && skipped == scanned)
        {
            if (++allSkipStreak >= kStreakFailOpen)
            {
                disabled = true;
                return true;
            }
            return false;
        }
        allSkipStreak = 0;
        return false;
    }
};

// Tier-2 NPC clock fallback when two-way #CK/#CR clock sync is unavailable:
// 2 s / 16-sample sliding-window 2nd-minimum (outlier-resistant) with immediate 3-packet
// step-reset when raw - base > 1.5 s (eliminating pause/alt-tab stalls).
struct ClockFallback
{
    static constexpr int kCap = 16;
    static constexpr double kWinS = 2.0;
    static constexpr double kStepThreshS = 1.5;
    static constexpr int kStepNeed = 3;

    struct Sample
    {
        double at = 0.0;
        double raw = 0.0;
    };

    Sample buf[kCap]{};
    int n = 0;
    Sample stepBuf[kStepNeed]{};
    int stepStreak = 0;

    void reset() noexcept
    {
        n = 0;
        stepStreak = 0;
    }

    double base_now() const noexcept
    {
        if (n <= 0)
            return 0.0;
        if (n == 1)
            return buf[0].raw;
        double m1 = 1e300;
        double m2 = 1e300;
        for (int i = 0; i < n; ++i)
        {
            const double v = buf[i].raw;
            if (v < m1)
            {
                m2 = m1;
                m1 = v;
            }
            else if (v < m2)
            {
                m2 = v;
            }
        }
        return m2;
    }

    double push_and_age(double now, double raw) noexcept
    {
        int w = 0;
        for (int i = 0; i < n; ++i)
        {
            if (now >= buf[i].at - 1.0 && (now - buf[i].at) <= kWinS)
                buf[w++] = buf[i];
        }
        n = w;

        if (n > 0)
        {
            const double base = base_now();
            if (raw - base > kStepThreshS)
            {
                stepBuf[stepStreak++] = {now, raw};
                if (stepStreak >= kStepNeed)
                {
                    for (int i = 0; i < kStepNeed; ++i)
                        buf[i] = stepBuf[i];
                    n = kStepNeed;
                    stepStreak = 0;
                    const double newBase = base_now();
                    return std::clamp(raw - newBase + 0.03, 0.0, 3.0);
                }
                return std::clamp(raw - base + 0.03, 0.0, 3.0);
            }
            stepStreak = 0;
        }
        else
        {
            stepStreak = 0;
        }

        if (n >= kCap)
        {
            std::memmove(buf, buf + 1, static_cast<size_t>(kCap - 1) * sizeof(Sample));
            n = kCap - 1;
        }
        buf[n++] = {now, raw};
        const double base = base_now();
        return std::clamp(raw - base + 0.03, 0.0, 3.0);
    }
};

// 64-bit FNV-1a hashed into [-2147483647, -1] (never 0, never INT32_MIN, zero signed overflow).
inline uint64_t fnv1a_64(std::string_view s) noexcept
{
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s)
    {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

inline int32_t syn_uid_from_name(std::string_view nm) noexcept
{
    const uint64_t h = fnv1a_64(nm);
    const uint32_t mag = static_cast<uint32_t>(h % 0x7FFFFFFEu) + 1u;
    return -static_cast<int32_t>(mag);
}

// 3D cover proximity gate: 2.5x Schmitt hysteresis (enter <= enterCm, exit > 2.5*enterCm),
// vertical bound |dz| <= 120 cm, and 0.25 s mode-switch cooldown.
struct CoverNearGate
{
    static constexpr double kExitRatio = 2.5;
    static constexpr double kMaxDzCm = 120.0;
    static constexpr double kCooldownS = 0.25;

    bool active = false;
    double switchAt = -100.0;

    void reset() noexcept
    {
        active = false;
        switchAt = -100.0;
    }

    bool step(bool wantCov, double dxyCm, double absDzCm, double now, double enterCm) noexcept
    {
        if (!wantCov)
        {
            if (active)
            {
                active = false;
                switchAt = now;
            }
            return false;
        }
        if (enterCm <= 0.0)
        {
            active = true;
            return true;
        }
        if (absDzCm > kMaxDzCm)
        {
            if (active)
            {
                active = false;
                switchAt = now;
            }
            return false;
        }
        const double exitCm = enterCm * kExitRatio;
        const bool cdReady = (now - switchAt) >= kCooldownS;
        if (!active)
        {
            if (dxyCm <= enterCm && cdReady)
            {
                active = true;
                switchAt = now;
            }
        }
        else if (dxyCm > exitCm && cdReady)
        {
            active = false;
            switchAt = now;
        }
        return active;
    }
};

// Debounced 2-state vendor authority handoff (follow vs. talking) plus bounded
// soft-hold while a local trade/vendor UI is open.
struct VendHandState
{
    static constexpr double kReleaseDebounceS = 0.5;
    static constexpr double kMaxDistCm = 600.0;
    static constexpr double kTradeHoldCapS = 60.0;

    bool talking = false;
    double untalkSince = -1.0;
    double holdSince = -1.0;

    void reset() noexcept
    {
        talking = false;
        untalkSince = -1.0;
        holdSince = -1.0;
    }

    bool step(bool rawTalking, bool actorAlive, bool meAlive, double dist2dCm, double now) noexcept
    {
        const bool within = actorAlive && meAlive && dist2dCm <= kMaxDistCm;
        if (rawTalking && within)
        {
            talking = true;
            untalkSince = -1.0;
            return true;
        }
        if (!talking)
        {
            untalkSince = -1.0;
            return false;
        }
        if (!within)
        {
            talking = false;
            untalkSince = -1.0;
            holdSince = -1.0;
            return false;
        }
        if (untalkSince < 0.0)
            untalkSince = now;
        else if (now - untalkSince >= kReleaseDebounceS)
        {
            talking = false;
            untalkSince = -1.0;
            holdSince = -1.0;
        }
        return talking;
    }

    bool should_hold_lost(bool isVend, bool tradeOrVendOpen, bool actorAlive, bool meAlive, double dist2dCm,
                          double now) noexcept
    {
        if (!isVend || !talking || !tradeOrVendOpen || !actorAlive || !meAlive || dist2dCm > kMaxDistCm)
        {
            holdSince = -1.0;
            return false;
        }
        if (holdSince < 0.0)
            holdSince = now;
        return (now - holdSince) <= kTradeHoldCapS;
    }
};

// Bit-masked read-modify-write for a single reflected FBoolProperty field inside a struct byte.
inline uint8_t seat_rmw_byte(uint8_t cur, uint8_t readMask, uint8_t writeBit, bool on) noexcept
{
    return static_cast<uint8_t>((cur & static_cast<uint8_t>(~readMask)) | (on ? writeBit : 0u));
}

// Relax cls_cut HP cap for immortal vendor/trader pawns spawned via natvendnpc.
inline bool vend_hp_accept(float maxHp, float clsCut, bool isVendNpc) noexcept
{
    return maxHp > 0.f && (isVendNpc || maxHp < clsCut);
}

enum class VendSpawnAction : uint8_t
{
    kWait = 0,
    kSpawnProto = 1,
    kSpawnFallbackCopy = 2,
    kGiveUp = 3
};

// Decide whether a fixed/vendor NPC row may proceed to spawn_sid, wait for native streaming,
// or fall back to Nola_NpcCopy after bounded proto-SID failures.
inline VendSpawnAction vend_spawn_policy(bool natvendnpc, bool natfixcreate, bool isVend, bool isFixed, double waitAgeS,
                                         double natfixwaitS, bool sidHere, bool hasNsid, int vendTries, bool protoBad,
                                         bool copyFallbackOk) noexcept
{
    if (!isVend && !isFixed)
        return VendSpawnAction::kSpawnProto;
    if (isVend && natvendnpc && hasNsid)
    {
        if (!natfixcreate)
            return VendSpawnAction::kWait;
        const double needWait = sidHere ? std::max(natfixwaitS, 30.0) : natfixwaitS;
        if (waitAgeS < needWait)
            return VendSpawnAction::kWait;
        if (!protoBad && vendTries < 2)
            return VendSpawnAction::kSpawnProto;
        return copyFallbackOk ? VendSpawnAction::kSpawnFallbackCopy : VendSpawnAction::kGiveUp;
    }
    if (!natfixcreate)
        return VendSpawnAction::kWait;
    const double needWait = sidHere ? std::max(natfixwaitS, 30.0) : natfixwaitS;
    if (waitAgeS < needWait)
        return VendSpawnAction::kWait;
    if (!protoBad)
        return VendSpawnAction::kSpawnProto;
    return copyFallbackOk ? VendSpawnAction::kSpawnFallbackCopy : VendSpawnAction::kGiveUp;
}

// A copy the client gave up on (repeated losses) is tried again after
// `giveupS` seconds; 0 keeps it given up for good.
inline bool giveup_expired(double giveupS, double gaveAt, double now) noexcept
{
    return giveupS > 0.0 && now - gaveAt >= giveupS;
}

// A host NPC whose copy never shows up (the client has not streamed that spot in) is retried with a growing delay
// instead of at a fixed rate. The delay doubles per consecutive timeout up to `kSpawnRetryMaxS`, at which point the
// NPC is parked (reported once). The episode starts over when the host NPC has moved on, or when the client has
// moved far enough that the area around the spot may have streamed in.
constexpr double kSpawnRetryBaseS = 1.5;
constexpr double kSpawnRetryMaxS = 30.0;
constexpr double kSpawnRetryHostMoveCm = 2000.0;
constexpr double kSpawnRetryClientMoveCm = 3000.0;

struct SpawnRetry
{
    int tries = 0;
    bool parked = false;
    uint32_t gen = 0;
    double hx = 0, hy = 0; // host position when the episode started
    double cx = 0, cy = 0; // client position at the last timeout
    double chkAt = -100;   // last time the movement check ran while waiting
};

inline double spawn_backoff_s(int tries) noexcept
{
    if (tries <= 0)
        return 0.0;
    double b = kSpawnRetryBaseS;
    for (int i = 1; i < tries && b < kSpawnRetryMaxS; ++i)
        b *= 2.0;
    return std::min(b, kSpawnRetryMaxS);
}

// `haveClient` is false when the client position is unknown; only the host movement counts then.
inline bool spawn_retry_moved(const SpawnRetry &r, double hx, double hy, double cx, double cy, bool haveClient) noexcept
{
    if (r.tries <= 0)
        return false;
    if (std::hypot(hx - r.hx, hy - r.hy) > kSpawnRetryHostMoveCm)
        return true;
    return haveClient && std::hypot(cx - r.cx, cy - r.cy) > kSpawnRetryClientMoveCm;
}

struct SpawnFailStep
{
    double backoffS = 0.0;
    bool park = false; // true on the one failure that reaches the cap
    int tries = 0;
};

// Records one spawn timeout and returns how long to wait before the next attempt.
inline SpawnFailStep spawn_retry_fail(SpawnRetry &r, uint32_t gen, double hx, double hy, double cx, double cy,
                                      bool haveClient) noexcept
{
    if (r.gen != gen || spawn_retry_moved(r, hx, hy, cx, cy, haveClient))
        r = SpawnRetry{};
    if (r.tries == 0)
    {
        r.gen = gen;
        r.hx = hx;
        r.hy = hy;
    }
    ++r.tries;
    r.cx = cx;
    r.cy = cy;
    SpawnFailStep s;
    s.tries = r.tries;
    s.backoffS = spawn_backoff_s(r.tries);
    if (!r.parked && s.backoffS >= kSpawnRetryMaxS)
    {
        r.parked = true;
        s.park = true;
    }
    return s;
}

// A host NPC whose copy was seen dead. The latch outlives the copy itself: when the copy is lost and respawned
// while the host row is still dead, the new body is made a corpse quietly instead of dying on screen again.
// `gen` is the host actor generation, so a reused uid never inherits the latch.
struct DeadLatch
{
    uint32_t gen = 0;
    bool confirmed = false;
    int noteState = -1; // last per-tick state reported: 0 dead, 1 host alive, -1 none

    void confirm(uint32_t g) noexcept
    {
        if (gen != g)
            *this = DeadLatch{};
        gen = g;
        confirmed = true;
    }
    bool respawn_silent(uint32_t g, bool hostAlive) const noexcept
    {
        return confirmed && gen == g && !hostAlive;
    }
    // True once per state change of a dead entry; repeated ticks in the same state stay quiet.
    bool note_due(uint32_t g, bool hostAlive) noexcept
    {
        if (gen != g)
            *this = DeadLatch{};
        gen = g;
        const int s = hostAlive ? 1 : 0;
        if (s == noteState)
            return false;
        noteState = s;
        return true;
    }
    void revived() noexcept
    {
        confirmed = false;
    }
};

// How a copy owns its actor. A soft adoption leaves the native actor to its own
// AI, so none of the drive, kinematic or kill paths apply to it.
namespace CopyHow
{
constexpr int kNone = 0;
constexpr int kAdoptHidden = 1;
constexpr int kSpawned = 2;
constexpr int kAdoptSoft = 3;
constexpr int kAdoptFull = 4;
} // namespace CopyHow

// A fixed (vendor / unique) host row keeps its native look: only a spawned
// fallback copy that was sent a look is dressed from it.
constexpr bool fixed_row_keeps_look(bool natfixed, uint32_t hostFl, int how, bool hasLook) noexcept
{
    return natfixed && (hostFl & 256u) != 0 && (how != CopyHow::kSpawned || !hasLook);
}

constexpr auto copy_how_name(int how) -> const char *
{
    switch (how)
    {
    case CopyHow::kAdoptHidden:
        return "adopt_hidden";
    case CopyHow::kSpawned:
        return "spawned";
    case CopyHow::kAdoptSoft:
        return "adopt_soft";
    case CopyHow::kAdoptFull:
        return "adopt_full";
    default:
        return "none";
    }
}

// True when the copy is driven by the native layer (orders, kinematics, kill
// paths): not a soft adoption and not vendor-latched.
constexpr bool npc_driven(int how, bool vend) noexcept
{
    return how != CopyHow::kAdoptSoft && !vend;
}

// An NPC is a vendor by identity, wherever it stands: a taken/listed vendor
// actor, vendor table proximity, the host's vendor flag for its uid, or a
// trade/vendor component. Local population code must never inert one.
constexpr bool vend_by_identity(bool vendActor, bool nearTable, bool hostFlagForUid, bool tradeComponent) noexcept
{
    return vendActor || nearTable || hostFlagForUid || tradeComponent;
}

// A native that local population code hid is adopted hidden, unless the host
// says it is a vendor (and not itself hidden): then it is restored and adopted
// soft, as a vendor.
constexpr int hidden_native_how(bool hostVendor, bool hostHidden) noexcept
{
    return (hostVendor && !hostHidden) ? CopyHow::kAdoptSoft : CopyHow::kAdoptHidden;
}

// An adopted vendor stays native (no orders, no kinematics) while the host
// flags it as a vendor. It leaves vendor mode for good (until the identity
// resets) once the host drops the vendor flag and the NPC is either in a
// threat state or has walked away from where it was taken, and nobody is
// trading with it. A vendor that merely loses the flag for a moment while
// standing still stays a vendor.
constexpr uint32_t kHostFlThreat = 16u;
constexpr uint32_t kHostFlVendor = 512u;
constexpr double kVendPromoteDispCm = 400.0;
// The threat or displacement has to persist this long before the promotion:
// a real vendor whose host flag drops for a moment (another NPC stands nearer
// the table) while it draws a weapon in a hub must not lose its vendor mode.
constexpr double kVendPromoteHoldS = 1.0;
constexpr double kVendLostGraceS = 20.0;

struct VendLatch
{
    bool released = false;
    bool anchored = false;
    double ax = 0.0, ay = 0.0;
    double condSince = -1.0;

    void reset() noexcept
    {
        *this = VendLatch{};
    }

    void anchor(double x, double y) noexcept
    {
        ax = x;
        ay = y;
        anchored = true;
    }

    // Vendor identity at take time: the host flag always latches, proximity to
    // a vendor table only until the NPC has been promoted out of vendor mode.
    bool latch(uint32_t hostFl, bool nearVendorTable) const noexcept
    {
        return (hostFl & kHostFlVendor) != 0 || (nearVendorTable && !released);
    }

    // Proximity re-latching of a live entry (never after a promotion).
    bool relatch_ok() const noexcept
    {
        return !released;
    }

    // Returns true when the entry leaves vendor mode this call. `how` is
    // promoted from a soft adoption to a full one so kinematics, orders and the
    // kill paths apply from now on.
    bool step(bool &vend, int &how, uint32_t hostFl, double hostX, double hostY, bool talking, double now) noexcept
    {
        if (!vend || talking || (hostFl & kHostFlVendor) != 0)
        {
            condSince = -1.0;
            return false;
        }
        if (!anchored)
        {
            anchor(hostX, hostY);
            return false;
        }
        const bool threat = (hostFl & kHostFlThreat) != 0;
        if (!threat && std::hypot(hostX - ax, hostY - ay) <= kVendPromoteDispCm)
        {
            condSince = -1.0;
            return false;
        }
        if (condSince < 0.0)
            condSince = now;
        if (now - condSince < kVendPromoteHoldS)
            return false;
        vend = false;
        released = true;
        if (how == CopyHow::kAdoptSoft)
            how = CopyHow::kAdoptFull;
        return true;
    }
};

// natkept=1 adopts every non-vendor native soft (undriven), except one that was
// promoted out of vendor mode in this life: that NPC is ordinary again.
constexpr bool kept_soft_adopt(int natkept, bool hostVendor, bool relatchOk) noexcept
{
    return !hostVendor && natkept == 1 && relatchOk;
}

// A vendor row the host stops sending for a moment is kept (not released and
// re-taken in a loop) for a grace period: beyond the normal lost timeout, or
// from the last row when the host explicitly dropped it.
inline bool vend_lost_hold(bool vend, bool hostDropped, double lostForS, double limitS) noexcept
{
    return vend && lostForS <= (hostDropped ? 0.0 : limitS) + kVendLostGraceS;
}

// Snapshot samples of a copy's host position (receive time stamped), shared by
// the kinematic mover and its offline test.
struct KinSmp
{
    double t, x, y, zg, yaw, vx, vy;
};

struct KinTarget
{
    double x = 0, y = 0, z = 0, yaw = 0, vx = 0, vy = 0, vz = 0;
};

inline bool kin_target(const KinSmp *s, int n, double rt, bool mut, double extMs, KinTarget &o) noexcept
{
    if (n <= 0)
        return false;
    const double vzLim = mut ? 900.0 : 400.0;
    if (rt <= s[0].t)
    {
        o = {s[0].x, s[0].y, s[0].zg, s[0].yaw, s[0].vx, s[0].vy, 0.0};
        return true;
    }
    for (int i = n - 1; i > 0; --i)
        if (s[i - 1].t <= rt && rt <= s[i].t)
        {
            const KinSmp &a = s[i - 1];
            const KinSmp &b = s[i];
            const double dt = std::max(0.001, b.t - a.t), k = (rt - a.t) / dt;
            o.x = a.x + (b.x - a.x) * k;
            o.y = a.y + (b.y - a.y) * k;
            o.z = a.zg + (b.zg - a.zg) * k;
            o.yaw = a.yaw + std::remainder(b.yaw - a.yaw, 360.0) * k;
            o.vx = (b.x - a.x) / dt;
            o.vy = (b.y - a.y) / dt;
            o.vz = std::clamp((b.zg - a.zg) / dt, -vzLim, vzLim);
            return true;
        }
    const KinSmp &b = s[n - 1];
    const double ex = std::min(rt - b.t, extMs / 1000.0);
    o = {b.x + b.vx * ex, b.y + b.vy * ex, b.zg, b.yaw, b.vx, b.vy, 0.0};
    return true;
}

// The floor snap accepts a hit only within [zg-50, zg+12] of the host's feet
// reference, and rejects a floor further below. That rejection is deliberate: a
// floor a storey down is what the probe finds under an NPC that stands on a
// ledge, stairs or a balcony edge (the lagging copy position is off the edge) or
// on something the probe cannot see (a physics prop, a vehicle). The host feet
// reference can also be wrong for a long time: a story zombie's copy hovered
// about 90 cm above the floor the client has, and sank to it every time it was
// knocked down. `HoverTrack` tells the two apart by persistence: the floor
// found below must be the same floor, at the same depth below the host's
// reference, for several probes taken over more than a second while the host
// NPC stands still, and nothing else solid may sit under its feet. A ledge or a
// stair changes depth as the NPC moves, and a one-off hit never repeats.
constexpr double kHoverMinDropCm = 50.0;   // the narrow window's lower bound
constexpr double kHoverMaxDropCm = 250.0;  // deeper is another storey
constexpr double kHoverSameCm = 10.0;      // anchor tolerance for xy-less quantities
constexpr double kHoverStillXyCm = 25.0;   // the probes may not wander further than this
constexpr double kHoverOffsetTolCm = 20.0; // a confirmed hover is kept while its depth varies by less
constexpr int kHoverSamples = 3;
constexpr double kHoverMinSpanS = 1.0;

struct HoverTrack
{
    int n = 0;
    double t0 = 0, x0 = 0, y0 = 0, zg0 = 0, floor0 = 0;
    bool grounded = false;
    double drop = 0;

    void reset() noexcept
    {
        n = 0;
        grounded = false;
        drop = 0;
    }

    // One probe result: `floorZ` is the first floor found below `zg` (the host feet reference). `still`: the host
    // NPC is standing. `supported`: a solid object on a channel the floor probe skips lies under the feet.
    // Returns true while the copy should stand on `floorZ`.
    bool feed(double now, double x, double y, double zg, double floorZ, bool still, bool supported) noexcept
    {
        const double d = zg - floorZ;
        if (supported || d <= kHoverMinDropCm || d > kHoverMaxDropCm)
        {
            reset();
            return false;
        }
        if (grounded)
        {
            if (std::fabs(d - drop) <= kHoverOffsetTolCm)
                return true;
            reset();
        }
        if (!still)
        {
            n = 0;
            return false;
        }
        if (n == 0 || std::hypot(x - x0, y - y0) > kHoverStillXyCm || std::fabs(zg - zg0) > kHoverSameCm ||
            std::fabs(floorZ - floor0) > kHoverSameCm)
        {
            n = 1;
            t0 = now;
            x0 = x;
            y0 = y;
            zg0 = zg;
            floor0 = floorZ;
            return false;
        }
        ++n;
        if (n >= kHoverSamples && now - t0 >= kHoverMinSpanS)
        {
            grounded = true;
            drop = d;
            return true;
        }
        return false;
    }
};

// The host sends its feet reference as the actor height minus the capsule half height. When the capsule is not
// where the body is (a shrunk or displaced capsule, a story actor posed by script) that reference is too high and
// every copy of the actor hovers by the difference. The skeletal mesh root of a standing character sits on its
// feet, so a mesh root persistently below the capsule bottom gives the host's own measure of the error. It is
// applied once several samples agree, and dropped again as soon as one does not.
constexpr double kFeetMeshMinCm = 25.0;
constexpr double kFeetMeshMaxCm = 200.0;
constexpr double kFeetSameCm = 10.0;
constexpr int kFeetSamples = 3;

struct FeetTrack
{
    int n = 0;
    double seen = 0;
    double applied = 0;

    // `meshDz` = mesh root height minus capsule bottom (negative: the mesh sits below the capsule). Returns the
    // correction (<= 0) to add to the feet reference.
    double feed(double meshDz) noexcept
    {
        if (meshDz > -kFeetMeshMinCm || meshDz < -kFeetMeshMaxCm)
        {
            n = 0;
            applied = 0;
            return 0.0;
        }
        if (n == 0 || std::fabs(meshDz - seen) > kFeetSameCm)
        {
            n = 1;
            seen = meshDz;
            applied = 0;
            return 0.0;
        }
        ++n;
        seen = meshDz;
        if (n >= kFeetSamples)
            applied = meshDz;
        return applied;
    }
};

// Mutant copies lag a lunge: the standing limits (30 ms playout, 100 ms
// extrapolation, snap at 200 cm) are tuned for walking speeds. When the host
// moves faster than 1.2x the class sprint speed, or the copy is already more
// than 150 cm behind, extrapolation grows to 150 ms and the position error is
// caught up smoothly (rate limited) instead of snapped, until the error is
// large enough to be a real discontinuity.
constexpr double kKinFastRatio = 1.2;
constexpr double kKinLiftErrCm = 150.0;
constexpr double kKinMutExtMs = 100.0;
constexpr double kKinMutExtFastMs = 150.0;
constexpr double kKinLiftSnapCm = 1200.0;
constexpr double kKinCatchMinCmS = 1200.0;
constexpr double kKinCatchRatio = 1.5;

struct KinCfg
{
    bool mut = false;
    double hostSp = 0.0; // host speed in cm/s
    double sprint = 0.0; // class sprint speed in cm/s (0 = unknown)
    double natkind = 60.0, natkinext = 250.0, natkinsnap = 300.0, natking = 10.0;
};

struct KinLimits
{
    double delayMs = 0.0, extMs = 0.0, snapXY = 0.0, gainXY = 0.0, maxCatchCmS = 0.0;
    bool lifted = false;
};

inline bool kin_fast(const KinCfg &c) noexcept
{
    return c.mut && c.sprint > 0.0 && c.hostSp > kKinFastRatio * c.sprint;
}

inline KinLimits kin_limits(const KinCfg &c, double errCm) noexcept
{
    KinLimits k;
    if (!c.mut)
    {
        k.delayMs = c.natkind;
        k.extMs = c.natkinext;
        k.snapXY = c.natkinsnap;
        k.gainXY = c.natking;
        return k;
    }
    const bool fast = kin_fast(c);
    k.lifted = fast || errCm > kKinLiftErrCm;
    k.delayMs = std::min(c.natkind, 30.0);
    k.extMs = std::min(c.natkinext, fast ? kKinMutExtFastMs : kKinMutExtMs);
    k.snapXY = k.lifted ? std::max(c.natkinsnap, kKinLiftSnapCm) : std::min(c.natkinsnap, 200.0);
    k.gainXY = std::max(c.natking, k.lifted ? 30.0 : 20.0);
    k.maxCatchCmS = k.lifted ? std::max(kKinCatchMinCmS, kKinCatchRatio * c.hostSp) : 0.0;
    return k;
}

struct KinXY
{
    double x = 0, y = 0;
    bool snapped = false;
};

// One frame of horizontal kinematic motion: advance along the target velocity,
// then close the remaining error.
inline KinXY kin_step_xy(double kx, double ky, const KinTarget &t, double dt, const KinCfg &c) noexcept
{
    kx += t.vx * dt;
    ky += t.vy * dt;
    const double ex = t.x - kx, ey = t.y - ky;
    const KinLimits L = kin_limits(c, std::hypot(ex, ey));
    if (std::hypot(ex, ey) > L.snapXY)
        return {t.x, t.y, true};
    const double kb = 1.0 - std::exp(-dt * L.gainXY);
    double sx = ex * kb, sy = ey * kb;
    if (L.maxCatchCmS > 0.0)
    {
        const double cap = L.maxCatchCmS * dt, m = std::hypot(sx, sy);
        if (m > cap)
        {
            sx *= cap / m;
            sy *= cap / m;
        }
    }
    return {kx + sx, ky + sy, false};
}

// The worst position errors seen by uid in one stats window, so an outlier in
// `npc.cli_stats` can be attributed to an actor.
struct DriftTop
{
    static constexpr int kN = 3;
    struct Row
    {
        int32_t uid = 0;
        double cm = 0.0;
    } r[kN];

    void reset() noexcept
    {
        for (Row &x : r)
            x = Row{};
    }

    void note(int32_t uid, double cm) noexcept
    {
        int lo = 0;
        for (int i = 0; i < kN; ++i)
        {
            if (r[i].uid == uid)
            {
                r[i].cm = std::max(r[i].cm, cm);
                return;
            }
            if (r[i].cm < r[lo].cm)
                lo = i;
        }
        if (cm > r[lo].cm)
            r[lo] = {uid, cm};
    }

    // "uid:cm,uid:cm,uid:cm" worst first, "-" when nothing was seen.
    std::string fmt() const
    {
        Row s[kN];
        std::copy(std::begin(r), std::end(r), std::begin(s));
        std::sort(std::begin(s), std::end(s), [](const Row &a, const Row &b) { return a.cm > b.cm; });
        std::string out;
        for (const Row &x : s)
        {
            if (x.cm <= 0.0)
                break;
            if (!out.empty())
                out += ',';
            out += std::to_string(x.uid) + ':' + std::to_string((long long)std::llround(x.cm));
        }
        return out.empty() ? std::string("-") : out;
    }
};

} // namespace s2n_cli
