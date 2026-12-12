#pragma once
// Periodic state digest (#SD): pure encode/decode, order-independent set hashing and the
// two-window mismatch streak. Header-only with no engine or OS dependencies so the offline
// tests can exercise it directly.
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace s2m::digest
{
inline uint64_t fnv64_str(std::string_view s, uint64_t h = 1469598103934665603ull)
{
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

inline uint64_t fnv64_i64(int64_t v, uint64_t h)
{
    for (int i = 0; i < 8; ++i)
    {
        h ^= static_cast<uint8_t>(static_cast<uint64_t>(v) >> (8 * i));
        h *= 1099511628211ull;
    }
    return h;
}

// splitmix64 finalizer: spreads each element hash so that wrapping sums do not cancel structure.
inline uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

// Order-independent set hash: callers fold each element with `acc += mix64(elem)`, so the result
// does not depend on the iteration order of unordered containers.
inline uint64_t set_add(uint64_t acc, uint64_t elemHash)
{
    return acc + mix64(elemHash);
}

enum Fam : uint8_t
{
    kTaken = 0,
    kQuest,
    kDrop,
    kWorld,
    kNpc,
    kFamCount
};

inline constexpr const char *kFamNames[kFamCount] = {"taken", "quest", "drop", "world", "npc"};

struct Digest
{
    bool ready = false; // false while the peer is loading or reloading: receivers suppress comparison
    uint64_t tk = 0;    // taken ledger
    uint64_t q = 0;     // quest applied counts
    uint64_t dr = 0;    // active drop registry
    uint64_t wd = 0;    // world doors and broken destructibles
    uint64_t np = 0;    // active NPC uids

    uint64_t fam(size_t i) const
    {
        switch (i)
        {
        case kTaken:
            return tk;
        case kQuest:
            return q;
        case kDrop:
            return dr;
        case kWorld:
            return wd;
        default:
            return np;
        }
    }
};

// Wire form: "0" when not ready, else "1;" + five fixed-width 16-digit hex fields (86 bytes).
inline std::string encode(const Digest &d)
{
    if (!d.ready)
        return "0";
    char buf[96];
    const int n = std::snprintf(buf, sizeof buf, "1;%016llx,%016llx,%016llx,%016llx,%016llx",
                                static_cast<unsigned long long>(d.tk), static_cast<unsigned long long>(d.q),
                                static_cast<unsigned long long>(d.dr), static_cast<unsigned long long>(d.wd),
                                static_cast<unsigned long long>(d.np));
    return std::string(buf, static_cast<size_t>(n));
}

inline bool parse_hex(std::string_view s, uint64_t &out)
{
    if (s.empty() || s.size() > 16)
        return false;
    uint64_t v = 0;
    for (char c : s)
    {
        uint64_t nib;
        if (c >= '0' && c <= '9')
            nib = static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            nib = static_cast<uint64_t>(c - 'a') + 10u;
        else if (c >= 'A' && c <= 'F')
            nib = static_cast<uint64_t>(c - 'A') + 10u;
        else
            return false;
        v = (v << 4) | nib;
    }
    out = v;
    return true;
}

// Returns false on malformed input; `out` is then left not ready.
inline bool decode(std::string_view raw, Digest &out)
{
    out = Digest{};
    if (raw == "0")
        return true;
    if (raw.size() < 2 || raw[0] != '1' || raw[1] != ';')
        return false;
    raw.remove_prefix(2);
    uint64_t v[kFamCount] = {};
    for (size_t i = 0; i < kFamCount; ++i)
    {
        const bool last = i + 1 == kFamCount;
        const size_t end = last ? raw.size() : raw.find(',');
        if (end == std::string_view::npos || !parse_hex(raw.substr(0, end), v[i]))
            return false;
        raw.remove_prefix(last ? end : end + 1);
    }
    out.ready = true;
    out.tk = v[kTaken];
    out.q = v[kQuest];
    out.dr = v[kDrop];
    out.wd = v[kWorld];
    out.np = v[kNpc];
    return true;
}

// Waits for a condition to hold continuously for `settle` seconds before the digest is trusted
// (covers join, load and reload windows).
struct Settle
{
    bool held = false;
    double since = 0;

    bool update(bool base, double now, double settle = 10.0)
    {
        if (!base)
        {
            held = false;
            return false;
        }
        if (!held)
        {
            held = true;
            since = now;
        }
        return now - since >= settle;
    }
    void reset()
    {
        held = false;
        since = 0;
    }
};

struct Event
{
    Fam fam = kTaken;
    uint64_t local = 0;
    uint64_t remote = 0;
    uint8_t streak = 0;
};

// Per-peer comparison state. A family fires only after its trigger streak of consecutive mismatched windows and at most
// once per `kCooldown` seconds while the mismatch persists. The taken ledger streams in #X batches for tens of seconds
// on large saves, so its streak counts only windows where neither side's value moved.
struct Tracker
{
    static constexpr uint8_t kTrigger = 2;
    static constexpr uint8_t kTakenTrigger = 18; // 18 windows of 10 s: a stable mismatch for 180 s
    static constexpr double kCooldown = 60.0;

    uint8_t streak[kFamCount] = {};
    double lastReportAt[kFamCount] = {-1e9, -1e9, -1e9, -1e9, -1e9};
    uint64_t lastL[kFamCount] = {};
    uint64_t lastR[kFamCount] = {};

    static uint8_t trigger(size_t fam)
    {
        return fam == static_cast<size_t>(kTaken) ? kTakenTrigger : kTrigger;
    }

    std::vector<Event> observe(const Digest &local, const Digest &remote, double now)
    {
        std::vector<Event> out;
        if (!local.ready || !remote.ready)
        {
            for (auto &s : streak)
                s = 0;
            return out;
        }
        for (size_t i = 0; i < kFamCount; ++i)
        {
            const uint64_t l = local.fam(i);
            const uint64_t r = remote.fam(i);
            const bool moved = l != lastL[i] || r != lastR[i];
            lastL[i] = l;
            lastR[i] = r;
            if (l == r || (i == static_cast<size_t>(kTaken) && moved))
            {
                streak[i] = 0;
                continue;
            }
            if (streak[i] < 255)
                ++streak[i];
            if (streak[i] >= trigger(i) && now - lastReportAt[i] >= kCooldown)
            {
                lastReportAt[i] = now;
                out.push_back(Event{static_cast<Fam>(i), l, r, streak[i]});
            }
        }
        return out;
    }

    void reset()
    {
        for (size_t i = 0; i < kFamCount; ++i)
        {
            streak[i] = 0;
            lastReportAt[i] = -1e9;
            lastL[i] = 0;
            lastR[i] = 0;
        }
    }
};

// Flight-recorder dumps are rate limited per (view, family): a persistent mismatch dumps once per kCooldown seconds.
struct FrGate
{
    static constexpr double kCooldown = 300.0;

    double at[kFamCount] = {-1e9, -1e9, -1e9, -1e9, -1e9};

    bool allow(Fam fam, double now)
    {
        if (now - at[fam] < kCooldown)
            return false;
        at[fam] = now;
        return true;
    }
};

// A remote view is compared only while its peer is up, live, in the world and not loading: the cached #SD of a loading
// or pawnless peer is stale by construction.
inline bool view_comparable(bool up, bool live, bool inWorld, bool loading)
{
    return up && live && inWorld && !loading;
}
} // namespace s2m::digest
