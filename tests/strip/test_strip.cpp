#include "s2m_strip.h"
namespace s2m_strip
{
auto strip(const std::string &raw, Report &rep, std::string &err, bool copyClean) -> int;
}

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace
{
auto slurp(const std::string &p, std::string &out) -> bool
{
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    std::ostringstream o;
    o << f.rdbuf();
    out = o.str();
    return true;
}

struct Oracle
{
    std::string file;
    int code = -1;
    size_t sizeIn = 0, sizeOut = 0;
    uint32_t removed[5] = {};
    std::map<std::tuple<std::string, std::string, std::string>, uint32_t> fixes;
};

auto read_log(const std::string &p, Oracle &o) -> bool
{
    std::ifstream f(p);
    if (!f)
        return false;
    std::string line;
    static const char *names[5] = {"Unit", "Container", "Item", "Marker", "Squad"};
    while (std::getline(f, line))
    {
        std::istringstream s(line);
        std::string k;
        s >> k;
        if (k == "file")
            o.file = line.substr(5);
        else if (k == "exit")
            s >> o.code;
        else if (k == "size")
            s >> o.sizeIn >> o.sizeOut;
        else if (k == "removed")
        {
            std::string t;
            uint32_t n;
            s >> t >> n;
            for (int i = 0; i < 5; ++i)
                if (t == names[i])
                    o.removed[i] = n;
        }
        else if (k == "fix")
        {
            std::string a, sec, kind;
            uint32_t n;
            s >> a >> sec >> kind >> n;
            o.fixes[{a, sec, kind}] = n;
        }
    }
    return o.code >= 0;
}

auto plant_refusal(const std::string &raw, const s2m_strip::Report &rep, std::string &out) -> bool
{
    if (rep.puppets.empty())
        return false;
    uint32_t nto;
    std::memcpy(&nto, raw.data() + 5, 4);
    const char hdr[] = "struct FUnitModel";
    size_t at = raw.find(hdr);
    if (at == std::string::npos)
        return false;
    size_t p = at + sizeof(hdr) - 1 + 4;
    uint16_t n;
    std::memcpy(&n, raw.data() + p, 2);
    p += 2 + (size_t)n * 8;
    while (p < nto && raw[p] == 0)
        ++p;
    if (p >= nto || raw[p] != 1)
        return false;
    out = raw;
    uint32_t id = rep.puppets.front();
    std::memcpy(&out[p + 1], &id, 4);
    return true;
}

struct W
{
    std::string b;
    void u8(uint8_t v)
    {
        b.push_back((char)v);
    }
    void u16(uint16_t v)
    {
        b.append((const char *)&v, 2);
    }
    void u32(uint32_t v)
    {
        b.append((const char *)&v, 4);
    }
    void u64(uint64_t v)
    {
        b.append((const char *)&v, 8);
    }
    void zeros(size_t n)
    {
        b.append(n, '\0');
    }
    void sid(uint16_t idx)
    {
        u8(0);
        u16(idx);
    }
    void fn(uint16_t idx)
    {
        u8(0);
        u16(idx);
    }
    void sec(const char *name)
    {
        u16((uint16_t)std::strlen(name));
        b.append(name);
    }
};

// The first unit component (c660) carrying a brain whose p50 block lists one known-unit entry per `mem` element.
void write_brain_memory(W &w, const std::vector<uint32_t> &mem)
{
    constexpr uint32_t kNull = 0xffffffffu;
    w.u32(kNull); // ref
    w.u8(0);      // no path
    w.u32(kNull); // squad
    w.u8(1);      // brain present
    w.u32(0);     // brain type
    w.u32(kNull); // b82634d
    w.u8(0);
    w.u8(0);
    w.u8(0);
    w.u8(0); // b826d7c
    w.u8(0);
    w.u8(0);
    w.zeros(4);
    w.u32(kNull);
    w.u8(0);
    w.u8(0);
    w.u8(0);
    w.u8(0);
    w.u32(0);
    w.u8(0);  // p48 absent
    w.u8(1);  // p50 present
    w.u32(0); // p50 type 0
    w.u32(kNull);
    w.u16(static_cast<uint16_t>(mem.size()));
    for (uint32_t ref : mem)
    {
        w.u32(ref);
        w.u8(0);
        w.zeros(24);
        w.u32(0);
        w.zeros(24);
        w.u32(0);
        w.u8(0);
        w.u32(0);
        w.u32(0);
        w.u32(0);
    }
    w.u32(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.sid(0);
    w.u32(0);
    w.u16(0);
    w.u16(0);
    w.u8(0); // p50_0 tail
    w.u8(0);
    w.u32(0);
    w.u32(kNull);
    w.u32(kNull);
    w.u16(0);
    w.u32(kNull);
    w.u8(0);
    w.u32(0);
    w.u8(0); // p58 absent
    w.u8(0); // b827dea absent
    w.u16(0);
    w.u16(0);
    w.u32(0);
    w.u8(0);
    w.u8(0); // c660 tail
    w.u8(0);
    w.u8(0);
}

void write_unit(W &w, uint16_t sidIdx, uint64_t q140, uint32_t ref58, bool withInv, uint32_t invRef,
                const std::vector<uint32_t> *brainMem = nullptr)
{
    constexpr uint32_t kNull = 0xffffffffu;
    w.u32(ref58);
    w.zeros(2);
    w.zeros(12);
    w.u32(kNull);
    w.u32(kNull);
    w.u64(0);
    w.u32(kNull);
    w.zeros(16);
    w.u32(kNull);
    w.u32(kNull);
    w.u64(0);
    w.u64(0);
    w.sid(sidIdx);
    w.u64(q140);
    w.zeros(32);
    w.u16(0);
    w.u32(0);
    w.zeros(48);
    w.zeros(8);
    w.zeros(3);
    w.u32(kNull);
    w.zeros(12);
    w.u32(0);
    w.u8(0);
    w.u64(0);
    w.zeros(8);
    w.u16(0);
    w.zeros(24);
    w.zeros(92);
    w.zeros(3);
    w.u8(0);
    w.u16(0);
    w.sid(0);
    w.u16(0);
    w.u16(0);
    w.zeros(0x60);
    w.u8(0);
    w.u32(kNull);
    w.u32(kNull);
    w.sid(0);
    // 14 component bools: c660(0), c668(1), c670(2), c678(3), ... c6c8(13)
    for (int c = 0; c < 14; ++c)
    {
        if (c == 0 && brainMem)
        {
            w.u8(1);
            write_brain_memory(w, *brainMem);
        }
        else if (c == 3 && withInv)
        {
            w.u8(1);
            w.u32(kNull);
            w.zeros(5);
            w.u8(0);
            w.zeros(8);
            w.zeros(2);
            for (int i = 0; i < 4; ++i)
                w.u32(kNull);
            w.u32(invRef);
            for (int i = 0; i < 17; ++i)
            {
                w.u8(0);
                w.u32(kNull);
            }
        }
        else
            w.u8(0);
    }
    // unit_tail
    w.zeros(2);
    w.u8(0);
    w.u8(0);
    w.u8(0);
    w.zeros(20);
    w.zeros(3);
    w.zeros(28);
    w.u8(0);
    w.zeros(20);
    w.zeros(4);
    w.zeros(2);
    w.zeros(4);
    w.u16(0);
    w.u32(0);
    w.zeros(2);
    w.u8(0);
}

// One squad behaviour group: `list230` unit refs, `m10` unit keys (a field with no strip rule), everything else empty.
void write_group(W &w, const std::vector<uint32_t> &m10, const std::vector<uint32_t> &list230)
{
    w.u16((uint16_t)list230.size());
    for (uint32_t u : list230)
        w.u32(u);
    w.u16((uint16_t)m10.size());
    for (uint32_t u : m10)
    {
        w.u32(u);
        w.zeros(24);
    }
    w.u16(0); // 230 s170 list
    w.u8(0);  // boolvec
    w.u8(0);  // boolvec
    w.u16(0); // 88 list
    w.u16(0); // brain list
    w.u32(0);
    w.u8(0);
    w.u8(0);
    w.u8(0);  // no task
    w.u16(0); // 4f8
    w.u16(0); // 4a8
    w.u16(0); // 458
}

// One squad record: the first group as given, optionally one 188 element keyed by `key188` whose own group lists
// `nested188` refs, everything else empty.
void write_squad(W &w, const std::vector<uint32_t> &m10, const uint32_t *key188 = nullptr,
                 const std::vector<uint32_t> &nested188 = {})
{
    w.u32(0xffffffffu); // sq_ref20
    w.u16(0);           // members
    w.u8(0);
    write_group(w, m10, {});
    w.u8(0);
    w.u32(key188 ? 1 : 0); // 188 list, 32-bit count
    if (key188)
    {
        w.u32(*key188);
        write_group(w, {}, nested188);
    }
    w.u8(0);
    for (int i = 0; i < 4; ++i)
        w.u16(0); // 70, 80, 90, a0
    w.u32(0xffffffffu);
    w.u32(0xffffffffu);
    w.u8(0);  // no 858 block
    w.u16(0); // f8
    w.u8(0);
    w.u8(0);
    w.u32(0);
    w.u32(0);
    w.u16(0); // blk24
    w.u8(0);  // no 850 block
    w.u32(0);
    w.u16(0); // 1e0
    w.u16(0); // 238
    w.u32(0);
    w.u8(0);
    w.u8(0); // no strategy
    w.u8(0);
}

auto make_synthetic_save(bool withPuppet, uint32_t undecodedWord, uint32_t unit0Ref58 = 0xffffffffu,
                         bool corruptBark = false, bool withSyntheticMarker = false,
                         const std::vector<uint32_t> *unit0BrainMem = nullptr,
                         const std::vector<uint32_t> *squadUnitKeys = nullptr, const uint32_t *squad188Key = nullptr,
                         const std::vector<uint32_t> &squad188Nested = {}) -> std::string
{
    constexpr uint32_t kNull = 0xffffffffu;
    constexpr uint64_t kSubj = 0x1122334455667788ULL;
    const uint32_t kContRef = (7u << 27) | 1u;
    const uint32_t kItemRef = (6u << 27) | 1u;
    W w;
    // Header (version 0xBC, pad, nto placeholder, plus planted IDs to prove HEADER is skipped)
    w.u32(0xBC);
    w.u8(0);
    w.u32(0); // nto patched later
    w.u32(1u);
    w.u32(kItemRef);

    // S_Unit
    w.sec("struct FUnitModel");
    w.u32(withPuppet ? 2 : 1);
    w.u16(0);
    w.u8(1);
    write_unit(w, 0, 0x9999ULL, unit0Ref58, false, kNull, unit0BrainMem);
    if (withPuppet)
    {
        w.u8(1);
        write_unit(w, 1, kSubj, kNull, true, kContRef);
    }

    w.sec("struct FModelAnomaly");
    w.u32(0);
    w.sec("struct FModelAnomalySpawner");
    w.u32(0);
    w.sec("struct FModelArtifactSpawner");
    w.u32(0);
    w.sec("struct FModelLair");
    w.u32(0);
    w.u16(0);
    w.sec("struct FModelMarker");
    if (withSyntheticMarker)
    {
        w.u32(1);
        w.u8(1);
        w.zeros(12);
        w.u32(0x0BB00000u); // synthetic party marker UID
        w.u32(kNull);
        w.u32(0);
        w.u8(0);
        w.u32(0);
        w.u32(0);
        w.u8(0);
        w.u16(0);
        w.u16(0);
        w.u8(0);
        w.u8(0);
    }
    else
        w.u32(0);
    w.sec("struct FModelSquad");
    if (squadUnitKeys)
    {
        w.u32(1);
        w.u8(1);
        write_squad(w, *squadUnitKeys, squad188Key, squad188Nested);
    }
    else
        w.u32(0);

    w.sec("struct FModelItem");
    if (withPuppet)
    {
        w.u32(2);
        w.u8(0);
        w.u8(1);
        w.u8(0);
        w.sid(0);
        w.u16(0);
        w.u16(0);
        w.u32(kContRef);
        w.u32(0);
        w.u8(0);
        w.u32(0);
        w.u8(0);
        w.u8(0);
        w.u8(0);
        w.u32(0);
        w.u32(0);
    }
    else
        w.u32(0);

    w.sec("struct FModelItemContainer");
    if (withPuppet)
    {
        w.u32(2);
        w.u16(0);
        w.u8(0);
        w.u8(1);
        w.u8(0);
        w.zeros(12);
        w.u32(1);
        w.sid(0);
        w.u16(0);
        w.sid(0);
        w.zeros(8);
        w.u16(1);
        w.u32(kItemRef);
        w.u16(0);
        w.zeros(4);
        w.u8(0);
        w.u32(0);
        w.u16(0);
        w.zeros(12);
        w.u32(0);
        w.u8(0);
        w.u8(0);
        w.u32(kNull);
        w.u32(0);
        w.zeros(16);
        w.u32(0);
        w.zeros(2);
    }
    else
    {
        w.u32(0);
        w.u16(0);
    }

    w.sec("struct FModelContextualAction");
    w.u32(0);

    // S_Zone: shape 7 with list of 5 unit refs [0, 10, 1, 20, 30]
    w.sec("struct FModelZone");
    w.u32(1);
    w.u8(1);
    w.zeros(12);
    w.u8(1);
    w.u32(7);
    w.u16(0);
    w.zeros(16);
    w.u32(0);
    w.u32(kNull);
    w.u16(5);
    w.u32(0);
    w.u32(10);
    w.u32(1);
    w.u32(20);
    w.u32(30);
    w.u16(0);
    w.zeros(8);
    w.u16(0);
    w.u8(0);

    w.sec("struct FDestructibleObjectModel");
    w.u32(0);
    w.sec("struct FModelPatrol");
    w.u32(0);
    w.sec("struct FInteractableObjectModel");
    w.u32(0);

    // S_Quicksilver: 0 pool + 11 tail records (exercises s64_a1_node_key deletion & kFh2[0..4])
    w.sec("struct FModelQuicksilverAnomaly");
    w.u32(0);
    // tail 1
    w.u64(0);
    w.u32(withPuppet ? 2 : 1);
    w.u64(0x5555ULL);
    w.fn(0);
    w.u64(0);
    w.u8(0);
    w.u64(0);
    if (withPuppet)
    {
        w.u64(kSubj);
        w.fn(0);
        w.u64(0);
        w.u8(0);
        w.u64(0);
    }
    w.u32(0);
    w.u32(0);
    w.u64(0);
    w.u8(0);
    w.u16(0);
    // tail 2..8
    w.u32(0);
    w.u32(0);
    w.u32(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u32(0);
    w.u16(0);
    // tail 9
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.zeros(64);
    w.u16(0);
    // tail 10
    w.u16(0);
    w.u16(0);
    w.u16(0);
    // tail 11 (f_h2_0..4)
    w.u16(1);
    w.u8(0);
    for (int i = 0; i < 5; ++i)
        w.u32(kNull);
    w.u8(0);
    w.u32(0);

    w.sec("class UGlobalVariableManager");
    w.u16(0);
    w.sec("class UScenarioManager");
    w.u32(0);
    for (int i = 0; i < 8; ++i)
        w.u16(0);
    w.sid(0);
    w.sid(0);
    w.u8(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u32(0);
    w.u32(0);

    w.sec("class UWorldMapManager");
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.sec("class UTriggerManager");
    w.u16(0);
    w.sec("class UAIFlashlightUseManager");
    w.u16(0);
    w.sec("class UALifePopulationManager");
    w.u32(0);
    for (int i = 0; i < 5; ++i)
        w.u16(0);
    w.sec("class UALifeDirector");
    w.u16(0);
    w.u8(0);
    w.sid(0);
    w.u8(0);
    w.u32(kNull);
    w.u16(0);
    w.u32(0);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u32(0);
    w.u8(0);

    w.sec("class UTeleportManager");
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.zeros(2);
    w.u16(0);
    w.zeros(16);
    w.u16(0);
    w.sid(0);
    w.zeros(12);
    w.zeros(16);
    w.u32(0);
    w.u8(0);
    w.zeros(16);
    w.u8(0);
    w.u16(0);
    w.u16(0);
    w.u32(kNull);
    w.u8(0);
    w.u32(0);
    w.zeros(10);
    for (int i = 0; i < 4; ++i)
        w.u16(0);

    w.sec("class UBarkManager");
    w.u16(0);
    w.zeros(64 * 12);
    w.u16(0);
    w.u16(0);
    w.zeros(64 * 2);
    w.zeros(64 * 8);
    w.u16(0);
    w.u16(0);
    w.u16(0);
    w.u32(0);
    w.u8(0);
    if (corruptBark)
        w.u8(0x7f); // extra trailing byte causes S.end != S.e0 -> kParse

    w.sec("struct FVolumeForEffectsModel");
    w.u32(0);

    // Undecoded section body
    w.sec("struct FUndecodedTestSection");
    w.u32(undecodedWord);

    // Patch nto
    uint32_t nto = (uint32_t)w.b.size();
    std::memcpy(&w.b[5], &nto, 4);

    // Name tables (2 groups: FName, SID) — also embed removed tagged ID in SID text to prove NAMETABLES is skipped
    w.u16(1);
    w.u16(1);
    w.u16(4);
    w.b.append("None");
    w.u16(1);
    w.u16(3);
    w.u16(10);
    w.b.append("NPC_Normal");
    w.u16(11);
    w.b.append("Nola_Coop_1");
    w.u16(4);
    w.u32(kItemRef);
    return w.b;
}

auto run_unit_tests() -> int
{
    int fails = 0;
    auto chk = [&](bool ok, const char *what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok)
            ++fails;
    };

    // 1. Clean save copyClean=true vs copyClean=false
    {
        std::string raw = make_synthetic_save(false, 0u);
        s2m_strip::Report r1, r2;
        std::string e1, e2;
        int c1 = s2m_strip::strip(raw, r1, e1);
        int c2 = s2m_strip::strip(raw, r2, e2, false);
        chk(c1 == s2m_strip::kOk && r1.removed[0] == 0 && r1.raw == raw && r1.outSize == raw.size(),
            "clean save copyClean=true copies raw");
        chk(c2 == s2m_strip::kOk && r2.removed[0] == 0 && r2.raw.empty() && r2.outSize == raw.size(),
            "clean save copyClean=false skips 23MiB copy");
    }

    // 2. Clean save with corrupt later section still returns kParse (schema validation parity when tape recording
    // skipped)
    {
        std::string raw = make_synthetic_save(false, 0u, 0xffffffffu, true);
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err, false);
        chk(rc == s2m_strip::kParse, "clean save skips tapes on secs 1..24 but still catches kParse schema errors");
    }

    // 3. Puppet save with low reused FUnitModel index (1) in undecoded section + HEADER + NAMETABLES -> no
    // false-positive, strips cleanly, idempotent
    {
        std::string raw = make_synthetic_save(true, 1u);
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err);
        chk(rc == s2m_strip::kOk && rep.removed[0] == 1 && rep.removed[1] == 1 && rep.removed[2] == 1 &&
                rep.fixTotal == 2,
            "puppet strip succeeds without false-positive on low type-0 int in undecoded section / HEADER / "
            "NAMETABLES");
        s2m_strip::Report r2;
        std::string e2;
        int rc2 = s2m_strip::strip(rep.raw, r2, e2);
        chk(rc2 == s2m_strip::kOk && r2.raw == rep.raw && r2.fixTotal == 0 && r2.removed[0] == 0,
            "stripped synthetic save is idempotent");
    }

    // 4. Undecoded section containing removed tagged ID ((6u<<27)|1) -> caught as kResidual
    {
        std::string raw = make_synthetic_save(true, (6u << 27) | 1u);
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err);
        chk(rc == s2m_strip::kResidual && !rep.residual.empty(),
            "undecoded section tagged ID ((v>>27)>=4) still triggers kResidual");
    }

    // 5. Unhandled decoded ref -> kUnhandled
    {
        std::string raw = make_synthetic_save(true, 1u, 1u);
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err);
        chk(rc == s2m_strip::kUnhandled, "unhandled decoded ref triggers kUnhandled");
    }

    // 6. 0 puppets + synthetic FModelMarker -> still strips S_Marker even when copyClean=false (Host save #5)
    {
        std::string raw = make_synthetic_save(false, 0u, 0xffffffffu, false, true);
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err, false);
        chk(rc == s2m_strip::kOk && rep.removed[0] == 0 && rep.removed[3] == 1 && !rep.raw.empty(),
            "marker-only save (0 puppets) strips synthetic S_Marker with copyClean=false");
        s2m_strip::Report r2;
        std::string e2;
        int rc2 = s2m_strip::strip(rep.raw, r2, e2, false);
        chk(rc2 == s2m_strip::kOk && r2.removed[0] == 0 && r2.removed[3] == 0 && r2.raw.empty(),
            "re-stripping marker-cleaned save is clean");
    }

    // 7. A live unit's brain lists the puppet among the units it knows: the entry is dropped, the live entries and
    // the count stay consistent, and the result matches a save that never had the puppet entry.
    {
        const std::vector<uint32_t> withPuppetEntry{0u, 1u};
        const std::vector<uint32_t> liveOnly{0u};
        const std::vector<uint32_t> onlyPuppetEntry{1u};
        const std::vector<uint32_t> empty{};
        std::string raw = make_synthetic_save(true, 1u, 0xffffffffu, false, false, &withPuppetEntry);
        s2m_strip::Report rep, ref;
        std::string err, refErr;
        int rc = s2m_strip::strip(raw, rep, err);
        int refRc = s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, &liveOnly), ref, refErr);
        chk(rc == s2m_strip::kOk && refRc == s2m_strip::kOk && rep.raw == ref.raw,
            "known-unit brain entry for a puppet is dropped and the rest of the list kept");
        chk(rep.fixes.count({"del-elem", "Unit", "hid2_e2f"}) == 1,
            "dropped entry is reported as a list-element delete");
        s2m_strip::Report r2;
        std::string e2;
        chk(s2m_strip::strip(rep.raw, r2, e2) == s2m_strip::kOk && r2.removed[0] == 0 && r2.fixTotal == 0,
            "stripped brain-entry save is clean on a second pass");
        s2m_strip::Report r3, r4;
        std::string e3, e4;
        int rc3 = s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, &onlyPuppetEntry), r3, e3);
        int rc4 = s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, &empty), r4, e4);
        chk(rc3 == s2m_strip::kOk && rc4 == s2m_strip::kOk && r3.raw == r4.raw,
            "dropping the only entry leaves the same bytes as an empty list");
    }

    // 8. A reference with no rule says which record holds it and what it points at.
    {
        std::string raw = make_synthetic_save(true, 1u, 1u);
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err);
        chk(rc == s2m_strip::kUnhandled && err.find("owner_class=NPC_Normal") != std::string::npos &&
                err.find("target_unit_class=Nola_Coop_1") != std::string::npos &&
                err.find("in_list_elem=0") != std::string::npos,
            "unhandled reference names the owner unit class, the target unit class and list membership");
    }

    // 9. A squad lists the puppet under a field no rule names: any reference to a NOLA unit that sits in a list
    // element drops that element, and the result is the save that never had the entry.
    {
        const std::vector<uint32_t> mixed{0u, 1u}, liveOnly{0u}, puppetOnly{1u}, none{};
        s2m_strip::Report rep, ref;
        std::string err, refErr;
        int rc = s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, nullptr, &mixed), rep, err);
        int refRc =
            s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, nullptr, &liveOnly), ref, refErr);
        chk(rc == s2m_strip::kOk && refRc == s2m_strip::kOk && rep.raw == ref.raw,
            "puppet unit key in a squad list with no field rule is dropped, the live key kept");
        chk(rep.fixes.count({"del-elem-puppet", "Squad", "g290_230_m10_unitkey"}) == 1,
            "dropped squad entry is reported as a generic puppet list-element delete");
        s2m_strip::Report r2;
        std::string e2;
        chk(s2m_strip::strip(rep.raw, r2, e2) == s2m_strip::kOk && r2.removed[0] == 0 && r2.fixTotal == 0,
            "squad save is clean on a second pass");
        s2m_strip::Report r3, r4;
        std::string e3, e4;
        int rc3 =
            s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, nullptr, &puppetOnly), r3, e3);
        int rc4 = s2m_strip::strip(make_synthetic_save(true, 1u, 0xffffffffu, false, false, nullptr, &none), r4, e4);
        chk(rc3 == s2m_strip::kOk && rc4 == s2m_strip::kOk && r3.raw == r4.raw,
            "dropping the only squad key leaves the same bytes as an empty list");
    }

    // 10. The generic drop only takes an element it can account for: a keyed element that carries its own nested
    // list of refs is refused as before, even though its key names a puppet.
    {
        const std::vector<uint32_t> none{}, live{0u};
        const uint32_t puppet = 1u;
        s2m_strip::Report empty, nested;
        std::string e1, e2;
        int rc1 = s2m_strip::strip(
            make_synthetic_save(true, 1u, 0xffffffffu, false, false, nullptr, &none, &puppet, none), empty, e1);
        int rc2 = s2m_strip::strip(
            make_synthetic_save(true, 1u, 0xffffffffu, false, false, nullptr, &none, &puppet, live), nested, e2);
        chk(rc1 == s2m_strip::kOk && empty.fixes.count({"del-elem-puppet", "Squad", "sq_188_unitkey"}) == 1,
            "a keyed squad element with only scalars behind the puppet key is dropped");
        chk(rc2 == s2m_strip::kUnhandled && e2.find("sq_188_unitkey") != std::string::npos &&
                e2.find("in_list_elem=1") != std::string::npos,
            "a keyed squad element holding a nested ref list is refused, not dropped");
    }

    std::printf("UNIT %s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
} // namespace

int main(int argc, char **argv)
{
    if (argc >= 2 && std::string(argv[1]) == "--unit")
        return run_unit_tests();
    if (argc < 2)
    {
        std::puts("usage: test_strip <oracle dir> [max files]");
        return 2;
    }
    std::string dir = argv[1];
    size_t maxFiles = argc > 2 ? (size_t)std::atoi(argv[2]) : 160;
    std::vector<std::string> files;
    {
        std::ifstream f(dir + "/files.txt");
        std::string l;
        while (std::getline(f, l))
            if (!l.empty())
                files.push_back(l);
    }
    int total = 0, okBytes = 0, okCounts = 0, okIdem = 0, idemTried = 0, refuseOk = 0, refuseTried = 0;
    double maxMs = 0, sumMs = 0;
    size_t maxMsIdx = 0;
    for (size_t i = 0; i < files.size() && (size_t)total < maxFiles; ++i)
    {
        char base[16];
        std::snprintf(base, sizeof base, "%03zu", i);
        Oracle o;
        if (!read_log(dir + "/" + base + ".log", o))
            continue;
        std::string raw;
        if (!slurp(files[i], raw))
        {
            std::printf("%s FAIL cannot read %s\n", base, files[i].c_str());
            ++total;
            continue;
        }
        ++total;
        s2m_strip::Report rep;
        std::string err;
        auto t0 = std::chrono::steady_clock::now();
        int rc = s2m_strip::strip(raw, rep, err);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        sumMs += ms;
        if (ms > maxMs)
        {
            maxMs = ms;
            maxMsIdx = i;
        }
        bool counts = rc == o.code;
        if (rc == 0)
        {
            for (int k = 0; k < 5; ++k)
                if (rep.removed[k] != o.removed[k])
                    counts = false;
            if (rep.fixes != o.fixes)
                counts = false;
        }
        bool bytes = false;
        if (rc == 0 && o.code == 0)
        {
            std::string exp;
            bytes = slurp(dir + "/" + base + ".bin", exp) && exp == rep.raw && rep.outSize == o.sizeOut;
        }
        else
            bytes = rc == o.code && rep.raw.empty();
        okBytes += bytes;
        okCounts += counts;
        bool pass = bytes && counts;
        if (rc == 0)
        {
            s2m_strip::Report r2;
            std::string e2;
            int rc2 = s2m_strip::strip(rep.raw, r2, e2);
            ++idemTried;
            bool idem = rc2 == 0 && r2.raw == rep.raw && r2.fixTotal == 0;
            for (int k = 0; k < 5; ++k)
                if (r2.removed[k])
                    idem = false;
            okIdem += idem;
            if (!idem)
            {
                pass = false;
                std::printf("%s idempotence FAIL rc=%d %s\n", base, rc2, e2.c_str());
            }
            if (refuseTried < 3)
            {
                std::string planted;
                if (plant_refusal(raw, rep, planted))
                {
                    s2m_strip::Report r3;
                    std::string e3;
                    int rc3 = s2m_strip::strip(planted, r3, e3);
                    ++refuseTried;
                    bool ok = rc3 == 2 && r3.raw.empty() && r3.outSize == 0;
                    refuseOk += ok;
                    std::printf("%s refusal rc=%d raw=%zu %s %s\n", base, rc3, r3.raw.size(), ok ? "ok" : "FAIL",
                                e3.c_str());
                }
            }
        }
        if (!pass)
            std::printf("%s FAIL rc=%d oracle=%d bytes=%d counts=%d err=%s\n", base, rc, o.code, (int)bytes,
                        (int)counts, err.c_str());
        else
            std::printf("%s ok %s %.0f ms\n", base, rep.summary().c_str(), ms);
        std::fflush(stdout);
    }
    int pass = 0;
    pass = okBytes < okCounts ? okBytes : okCounts;
    std::printf("bytes %d/%d counts %d/%d idempotent %d/%d refusal %d/%d\n", okBytes, total, okCounts, total, okIdem,
                idemTried, refuseOk, refuseTried);
    std::printf("time: max %.0f ms (file %zu), mean %.0f ms\n", maxMs, maxMsIdx, total ? sumMs / total : 0.0);
    bool all = total > 0 && okBytes == total && okCounts == total && okIdem == idemTried && refuseOk == refuseTried &&
               refuseTried > 0;
    if (all)
        std::printf("PASS %d/%d\n", pass, total);
    else
        std::printf("FAIL %d/%d\n", pass, total);
    return all ? 0 : 1;
}
