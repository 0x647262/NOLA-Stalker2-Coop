#pragma once
// Aggro hold for a downed player. While a player is downed, every hostile NPC's personal relation toward that
// player's entity is held at neutral so the NPC stops treating it as an enemy; the original value is remembered and
// written back when the player is up again. The relation reads/writes go through RelIo (native relation table in the
// game, a fake in tests).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace s2m::damage::downaggro
{
// Relation level of a hostile pair (index 0 of the game's RelationLevelRanges: values up to -800).
constexpr int kEnemyLevel = 0;
// Level written while held: the neutral band (-200..200).
constexpr int kNeutralLevel = 2;
constexpr int32_t kNeutral = 0;
constexpr size_t kMaxHeld = 128;
// NPCs farther than this from the downed player are left alone until they come closer (cm).
constexpr double kRadiusCm = 15000.0;
constexpr double kSweepSec = 1.0;
// A player that stands up (or whose state flickers) is released only after this long, so one stale snapshot cannot
// hand the hostile NPCs their target back for a tick.
constexpr double kReleaseSec = 1.0;
// An NPC still focused on the downed player this long after its relation was neutralised is reported once.
constexpr double kStuckSec = 3.0;

struct RelIo
{
    int (*get)(uint32_t a, uint32_t b, int32_t &value, int &level) = nullptr;
    int (*set)(uint32_t a, uint32_t b, int32_t value) = nullptr;
};
// Tests replace the functions; null entries fall back to the game's relation table.
inline RelIo &io()
{
    static RelIo r;
    return r;
}

// Mirror of the game's RelationLevelRanges: 0 enemy, 1 disaffection, 2 neutral, 3 friend, 4 self.
inline int level_of(int64_t v)
{
    if (v <= -800)
        return 0;
    if (v <= -201)
        return 1;
    if (v <= 200)
        return 2;
    if (v < 100000)
        return 3;
    return 4;
}

// A write that did not land (the table keeps the faction base and adds the written value, or ignores a repeat) is
// retried once with the missing difference added. nullopt: the read-back already shows the wanted level.
inline std::optional<int32_t> retry_value(int32_t want, int gotLevel, int32_t got)
{
    if (gotLevel == level_of(want))
        return std::nullopt;
    const int64_t next = static_cast<int64_t>(want) + (static_cast<int64_t>(want) - static_cast<int64_t>(got));
    return static_cast<int32_t>(std::clamp<int64_t>(next, -2000000, 2000000));
}

// Same for a write that must land on the exact value (restoring a saved relation), not just in its level: the table
// stores the written value on top of the pair's faction base, so a saved total written back as it is overshoots by
// the base while staying in the same level. `put` is what was last written.
inline std::optional<int32_t> retry_exact(int32_t put, int32_t want, int32_t got)
{
    if (got == want)
        return std::nullopt;
    const int64_t next = static_cast<int64_t>(put) + (static_cast<int64_t>(want) - static_cast<int64_t>(got));
    return static_cast<int32_t>(std::clamp<int64_t>(next, -2000000, 2000000));
}

// Debounced on/off for one downed player.
struct Latch
{
    enum class Edge
    {
        none,
        on,
        off
    };
    bool on = false;
    double offSince = -1;
    // `graceSec` 0 releases on the first tick without `want`.
    Edge step(bool want, double now, double graceSec)
    {
        if (want)
        {
            offSince = -1;
            if (on)
                return Edge::none;
            on = true;
            return Edge::on;
        }
        if (!on)
            return Edge::none;
        if (offSince < 0)
            offSince = now;
        if (now - offSince < graceSec)
            return Edge::none;
        on = false;
        offSince = -1;
        return Edge::off;
    }
};

struct Entry
{
    uint32_t npc = 0;
    int32_t orig = 0;
    double focusSince = -1;
    bool stuckLogged = false;
    // The NPC is (not) still focused on the downed player. True once, when it has been for kStuckSec.
    bool note_focus(bool focused, double now)
    {
        if (!focused)
        {
            focusSince = -1;
            return false;
        }
        if (focusSince < 0)
            focusSince = now;
        if (stuckLogged || now - focusSince < kStuckSec)
            return false;
        stuckLogged = true;
        return true;
    }
};

struct Book
{
    enum class Do
    {
        none,
        take,
        reassert
    };
    int64_t ent = 0; // entity uid the held relations point at
    std::vector<Entry> held;

    const Entry *find(uint32_t npc) const
    {
        for (const Entry &e : held)
            if (e.npc == npc)
                return &e;
        return nullptr;
    }
    bool holds(uint32_t npc) const
    {
        return find(npc) != nullptr;
    }
    // What to do with an NPC whose relation toward the entity currently reads `level`. A hostile pair is taken (or
    // pushed back to neutral if the game made it hostile again while held); anything else is already harmless.
    Do see(uint32_t npc, int level) const
    {
        if (level != kEnemyLevel)
            return Do::none;
        if (holds(npc))
            return Do::reassert;
        return held.size() < kMaxHeld ? Do::take : Do::none;
    }
    Entry &add(uint32_t npc, int32_t orig)
    {
        Entry e;
        e.npc = npc;
        e.orig = orig;
        held.push_back(e);
        return held.back();
    }
    void drop(uint32_t npc)
    {
        held.erase(std::remove_if(held.begin(), held.end(), [&](const Entry &e) { return e.npc == npc; }), held.end());
    }
    // The entity was replaced: relations written for the old one are meaningless now. Returns how many were dropped.
    size_t retarget(int64_t e)
    {
        size_t n = 0;
        if (ent != e)
        {
            n = held.size();
            held.clear();
            ent = e;
        }
        return n;
    }
    void clear()
    {
        held.clear();
        ent = 0;
    }
};

// Held relations that were in the game's tables when a save was serialized. They are written beside the save and put
// back after that save is loaded, so a save taken while a player is down cannot leave NPCs neutral for good.
struct Saved
{
    uint32_t ent = 0, npc = 0;
    int32_t orig = 0;
};
constexpr size_t kMaxSaved = 5 * kMaxHeld;
// Window after a pre-save restore during which the hold is not re-applied (the save is still being written).
constexpr double kSaveWindowSec = 2.0;
// A loaded world gets this long to bring its entities up before leftovers are put back, then retries.
constexpr double kRecoverDelaySec = 3.0;
constexpr double kRecoverRetrySec = 1.0;
constexpr int kRecoverTries = 8;

inline bool uid_ok(int64_t u)
{
    return u >= 0 && u < 0xfffffff0ll;
}

// Save slot GUIDs are 32 hex digits; anything else never names a sidecar.
inline bool guid_ok(std::string_view g)
{
    if (g.empty() || g.size() > 40)
        return false;
    for (char c : g)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    return true;
}

inline std::string sidecar_name(std::string_view guid)
{
    std::string n = "nola_aggro_";
    for (char c : guid)
        n += (c >= 'a' && c <= 'f') ? static_cast<char>(c - 'a' + 'A') : c;
    return n + ".dat";
}

inline std::string encode_saved(const std::vector<Saved> &v)
{
    std::string o = "nola_aggro 1\n";
    for (const Saved &s : v)
        o += std::to_string(s.ent) + ' ' + std::to_string(s.npc) + ' ' + std::to_string(s.orig) + '\n';
    return o;
}

// Strict: any malformed line rejects the whole file. An entry whose saved value is not a hostile relation is never
// written by the hold, so it is refused rather than replayed.
inline bool decode_saved(std::string_view text, std::vector<Saved> &out)
{
    out.clear();
    constexpr std::string_view kHead = "nola_aggro 1\n";
    if (text.substr(0, kHead.size()) != kHead)
        return false;
    text.remove_prefix(kHead.size());
    while (!text.empty())
    {
        const size_t nl = text.find('\n');
        if (nl == std::string_view::npos)
            return out.clear(), false;
        std::string_view line = text.substr(0, nl);
        text.remove_prefix(nl + 1);
        int64_t f[3] = {};
        for (int i = 0; i < 3; ++i)
        {
            const char *b = line.data(), *e = line.data() + line.size();
            auto r = std::from_chars(b, e, f[i]);
            if (r.ec != std::errc() || r.ptr == b || (i < 2 && (r.ptr == e || *r.ptr != ' ')) || (i == 2 && r.ptr != e))
                return out.clear(), false;
            line.remove_prefix(static_cast<size_t>(r.ptr - b) + (i < 2 ? 1 : 0));
        }
        if (!uid_ok(f[0]) || !uid_ok(f[1]) || f[2] < -2000000 || f[2] > 2000000 || level_of(f[2]) != kEnemyLevel ||
            out.size() >= kMaxSaved)
            return out.clear(), false;
        out.push_back({static_cast<uint32_t>(f[0]), static_cast<uint32_t>(f[1]), static_cast<int32_t>(f[2])});
    }
    return true;
}

// Should the hold be active for this player right now.
inline bool want_hold(bool flagOn, bool downed)
{
    return flagOn && downed;
}
} // namespace s2m::damage::downaggro
