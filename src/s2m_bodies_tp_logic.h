#pragma once
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Pure logic helpers for pid-keyed far-body look caching and bounded post-teleport orphan cleanup.
namespace m01::tplg
{

inline constexpr size_t kFarLookCap = 16;

template <typename T> struct FarLookLru
{
    struct Entry
    {
        T value{};
        uint64_t lru = 0;
    };

    std::unordered_map<int, Entry> byPid;
    uint64_t clock = 0;

    T *find(int pid)
    {
        auto it = byPid.find(pid);
        if (it == byPid.end())
            return nullptr;
        it->second.lru = ++clock;
        return &it->second.value;
    }

    const T *peek(int pid) const
    {
        auto it = byPid.find(pid);
        return it == byPid.end() ? nullptr : &it->second.value;
    }

    T &put(int pid, T val)
    {
        auto it = byPid.find(pid);
        if (it != byPid.end())
        {
            it->second.value = std::move(val);
            it->second.lru = ++clock;
            return it->second.value;
        }
        while (byPid.size() >= kFarLookCap)
        {
            auto oldest = byPid.begin();
            for (auto jt = byPid.begin(); jt != byPid.end(); ++jt)
            {
                if (jt->second.lru < oldest->second.lru)
                    oldest = jt;
            }
            byPid.erase(oldest);
        }
        auto [ins, ok] = byPid.emplace(pid, Entry{std::move(val), ++clock});
        return ins->second.value;
    }

    bool erase(int pid)
    {
        return byPid.erase(pid) > 0;
    }

    void clear()
    {
        byPid.clear();
        clock = 0;
    }

    size_t size() const
    {
        return byPid.size();
    }
};

inline bool is_nola_body_proto_sid(std::string_view sid)
{
    return sid == "Nola_RemotePlayer" || sid == "Nola_RemoteTarget" || sid == "Nola_Puppet" || sid == "Nola_Target";
}

// Match a post-teleport stray body candidate. When prototype SID is readable, require an explicit NOLA
// body prototype SID so modded high-HP NPCs are never misclassified; fall back to MaxHP only when SID
// cannot be read.
inline bool tpkill_match(bool isBody, bool natOwn, bool storyNpc, bool sidOk, std::string_view sid, bool hpOk,
                         double maxHp)
{
    if (isBody || natOwn || storyNpc)
        return false;
    if (sidOk)
        return is_nola_body_proto_sid(sid);
    return hpOk && (maxHp == 100000.0 || maxHp == 5000.0);
}

inline bool tpdrop_allowed(bool isHost, bool hostCineOn, bool remoteCineOn)
{
    return !(isHost ? hostCineOn : remoteCineOn);
}

struct TpKillState
{
    static constexpr int kLateCap = 8;
    static constexpr double kGoneExtraS = 2.0;
    static constexpr double kLateExtraS = 4.0;
    static constexpr double kLateScanPeriodS = 0.5;

    std::optional<double> goneUntil;
    std::unordered_set<uint64_t> goneAddrs;
    std::optional<double> lateUntil;
    int lateKilled = 0;
    double lateScanAt = -1e9;

    void clear()
    {
        goneUntil.reset();
        goneAddrs.clear();
        lateUntil.reset();
        lateKilled = 0;
        lateScanAt = -1e9;
    }

    void on_teleport(double now, double bodywait, const std::vector<uint64_t> &destroyedAddrs)
    {
        goneAddrs.clear();
        for (uint64_t a : destroyedAddrs)
        {
            if (a != 0)
                goneAddrs.insert(a);
        }
        const double bw = bodywait > 0.0 ? bodywait : 0.0;
        if (!goneAddrs.empty())
            goneUntil = now + bw + kGoneExtraS;
        else
            goneUntil.reset();
        lateUntil = now + bw + kLateExtraS;
        lateKilled = 0;
        lateScanAt = -1e9;
    }

    // Returns true while destroyed teleport bodies are still settling (bounded by bodywait + 2 s).
    bool gone_busy(double now, const std::unordered_set<uint64_t> &stillValid)
    {
        if (!goneUntil)
            return false;
        for (auto it = goneAddrs.begin(); it != goneAddrs.end();)
        {
            if (stillValid.count(*it) == 0)
                it = goneAddrs.erase(it);
            else
                ++it;
        }
        if (goneAddrs.empty() || now >= *goneUntil)
        {
            goneUntil.reset();
            goneAddrs.clear();
            return false;
        }
        return true;
    }

    // Returns true when a throttled (0.5 s) bounded (<= 8 kills) late-orphan scan should run.
    bool should_scan_late(double now)
    {
        if (!lateUntil)
            return false;
        if (now >= *lateUntil || lateKilled >= kLateCap)
        {
            lateUntil.reset();
            return false;
        }
        if (now - lateScanAt < kLateScanPeriodS)
            return false;
        lateScanAt = now;
        return true;
    }

    bool can_kill_late() const
    {
        return lateKilled < kLateCap;
    }

    void note_late_kill()
    {
        ++lateKilled;
        if (lateKilled >= kLateCap)
            lateUntil.reset();
    }
};

} // namespace m01::tplg
