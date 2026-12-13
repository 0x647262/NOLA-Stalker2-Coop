#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace s2x_is
{
struct IState
{
    std::string sid;
    bool hasDur = false;
    uint32_t dur = 0;
    std::vector<std::string> upg;
    std::vector<std::string> att;
    bool hasAmmo = false;
    int32_t rounds = 0;
    std::string ammo;
    std::vector<std::pair<char, std::string>> ext;
    auto plain() const -> bool;
};

struct Inst
{
    uint32_t uid = 0;
    long long n = 0;
    IState st;
};

// Longest text one item may carry and one decoder accepts. Sized from the shipped item data: the longest upgrade set
// is an exoskeleton armor with 23 upgrades (1334 characters), a weapon adds up to eight attachments (44 characters at
// most each); with the other aspects the longest real item is about 1.5 KB. Only records and per-item fields use it
// (the player record's stored item text, the stash line of one item): a peer with the older cap refuses just that
// item.
constexpr size_t kMaxText = 2048;
// Longest list text encList emits. Every older build refuses a whole list past this size, so lists that go to a peer
// (container take/put keys, drop states, #IDS) never exceed it; the states that do not fit are counted by encList.
constexpr size_t kLegacyMaxText = 600;

// Altered-item dynamic state: AArtifactWeird{Bolt,Flower,Ball} keep per-instance state that the plain item
// record does not expose. It travels as optional single-letter `ext` tokens, so text written before a producer could
// read them stays byte-identical (absent token == unknown), and `dec()` already round-trips unknown ext keys.
// Ranges are the shipped prototype values (ItemPrototypes.cfg, template AArtifactWeird*):
//   Bolt   MaxCharge = 300            (bUseCharge = false on this build, so charge is inert today)
//   Flower EffectsDuration = 7200     (WakeUpEffectSIDs[0] = FlairDistanceModifierEffect)
//   Ball   MinWeight = 0.5 kg .. MaxWeight = 7.5 kg
//
// Verified against Stalker2-Win64-Shipping.exe (build 26123434): the executable interns no
// `AArtifactWeird{Bolt,Flower,Ball}` UClass name -- the actors are Blueprint subclasses of `AArtifact`
// (`BP_AArtifactBolt`, `BP_AArtifactBall`, ...) -- and the artifact classes expose no charge, bloom-timer or
// absorbed-weight UPROPERTY/UFunction; `MaxCharge`/`bUseCharge`/`EffectsDuration` only appear as prototype
// config keys and `ArtifactAbsorbCooldown`/`ArtifactPullForce` are static prototype tuning. The live
// per-instance values are therefore C++-only with no reflected accessor, so these tokens stay
// informational: encode/decode round-trips them byte-exactly and nothing reads or writes native memory.
inline constexpr char kExtBoltCharge = 'q';
inline constexpr char kExtFlowerBloom = 'b';
inline constexpr char kExtBallWeight = 'w';
inline constexpr int kBoltChargeMax = 300;
inline constexpr int kFlowerBloomMaxS = 7200;
inline constexpr int kBallWeightMinG = 500;
inline constexpr int kBallWeightMaxG = 7500;

struct Altered
{
    bool hasCharge = false;
    int charge = 0;
    bool hasBloom = false;
    int bloom = 0;
    bool hasWeight = false;
    int weightG = 0;
};

namespace altered_detail
{
inline auto find(const IState &s, char k) -> const std::string *
{
    for (const auto &e : s.ext)
        if (e.first == k)
            return &e.second;
    return nullptr;
}
// Decimal only and range-checked: a malformed or out-of-range token means "unknown", never a clamped guess.
inline auto num(const std::string &v, int lo, int hi, int &out) -> bool
{
    if (v.empty() || v.size() > 6)
        return false;
    int n = 0;
    for (char c : v)
    {
        if (c < '0' || c > '9')
            return false;
        n = n * 10 + (c - '0');
    }
    if (n < lo || n > hi)
        return false;
    out = n;
    return true;
}
inline void put(IState &s, char k, int v, bool has)
{
    for (auto it = s.ext.begin(); it != s.ext.end(); ++it)
        if (it->first == k)
        {
            if (has)
                it->second = std::to_string(v);
            else
                s.ext.erase(it);
            return;
        }
    if (has)
        s.ext.push_back({k, std::to_string(v)});
}
} // namespace altered_detail

// Reads the three altered-item tokens; every field stays false when its token is absent or out of range.
inline auto alteredOf(const IState &s) -> Altered
{
    Altered a;
    if (const std::string *v = altered_detail::find(s, kExtBoltCharge))
        a.hasCharge = altered_detail::num(*v, 0, kBoltChargeMax, a.charge);
    if (const std::string *v = altered_detail::find(s, kExtFlowerBloom))
        a.hasBloom = altered_detail::num(*v, 0, kFlowerBloomMaxS, a.bloom);
    if (const std::string *v = altered_detail::find(s, kExtBallWeight))
        a.hasWeight = altered_detail::num(*v, kBallWeightMinG, kBallWeightMaxG, a.weightG);
    return a;
}

// Writes (or clears, when the matching has* is false) the altered-item tokens, keeping ext order stable.
inline void alteredSet(IState &s, const Altered &a)
{
    altered_detail::put(s, kExtBoltCharge, a.charge, a.hasCharge);
    altered_detail::put(s, kExtFlowerBloom, a.bloom, a.hasBloom);
    altered_detail::put(s, kExtBallWeight, a.weightG, a.hasWeight);
}

auto durOf(float f) -> uint32_t;
auto durF(uint32_t bits) -> float;
auto sidOk(const std::string &s) -> bool;
auto textOk(const std::string &s, size_t cap = kMaxText) -> bool;
auto enc(const IState &s) -> std::string;
auto dec(const std::string &text, IState &out, size_t cap = kMaxText) -> bool;
auto encSid(const IState &s) -> std::string;
auto decSid(const std::string &text, IState &out, size_t cap = kMaxText) -> bool;
// Entries that do not fit in kLegacyMaxText are left out, from the first one that does not fit on; *dropped (when
// given) receives how many.
auto encList(const std::vector<IState> &v, size_t *dropped = nullptr) -> std::string;
auto decList(const std::string &text, std::vector<IState> &out, size_t cap = kMaxText) -> bool;
auto same(const IState &a, const IState &b) -> bool;
auto score(const IState &want, const IState &have) -> int;
auto pick(const IState &want, const std::vector<Inst> &cands, const std::vector<bool> &used) -> int;
auto show(const IState &s) -> std::string;

struct Plan
{
    std::vector<int> keep;
    std::vector<std::pair<int, IState>> apply;
    std::vector<IState> create;
    std::vector<long long> left;
};
auto expand(const std::vector<Inst> &v, bool statefulOnly) -> std::vector<IState>;
auto ofSid(const std::vector<IState> &v, const std::string &sid) -> std::vector<IState>;
auto minus(const std::vector<IState> &a, const std::vector<IState> &b) -> std::vector<IState>;
auto common(const std::vector<IState> &a, const std::vector<IState> &b) -> std::vector<IState>;
auto plan(const std::vector<IState> &want, const std::vector<Inst> &have) -> Plan;
auto pickRm(const IState &want, const std::vector<Inst> &have, std::vector<long long> &left) -> int;
auto pickSpare(const std::string &sid, const std::vector<Inst> &have, std::vector<long long> &left) -> int;
} // namespace s2x_is
