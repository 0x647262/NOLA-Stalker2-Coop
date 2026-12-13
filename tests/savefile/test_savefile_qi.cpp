#include "../../src/s2m_savefile.h"
#include "../../src/s2m_vault_meta.h"
#include "../../src/s2x_overlay_logic.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace s2m_savefile;

namespace
{
int g_n = 0, g_ok = 0;
void check(bool c, const std::string &what)
{
    ++g_n;
    if (c)
        ++g_ok;
    std::printf("%s %s\n", c ? "ok  " : "FAIL", what.c_str());
}

void w8(std::string &b, uint8_t v)
{
    b.push_back((char)v);
}
void w16(std::string &b, uint16_t v)
{
    b.append(reinterpret_cast<const char *>(&v), 2);
}
void w32(std::string &b, uint32_t v)
{
    b.append(reinterpret_cast<const char *>(&v), 4);
}
void w64(std::string &b, uint64_t v)
{
    b.append(reinterpret_cast<const char *>(&v), 8);
}
void wzero(std::string &b, size_t n)
{
    b.append(n, '\0');
}
void wsec(std::string &b, const std::string &s)
{
    w16(b, (uint16_t)s.size());
    b += s;
}
void wsid(std::string &b, uint16_t i)
{
    w8(b, 0);
    w16(b, i);
}

struct SpecItem
{
    uint16_t sidIdx;
    uint32_t count;
    uint16_t gx, gy;
    uint32_t owner;
};

std::string make_save(const std::vector<std::string> &sidNames, const std::vector<SpecItem> &items,
                      const std::vector<uint32_t> &arr110, const std::vector<GridPos> &grid, uint32_t money,
                      const uint32_t hand[4], const uint32_t slotV[17], const uint16_t quickIdx[4] = nullptr)
{
    Names nm;
    nm.groups.resize(2);
    nm.groups[0].resize(1);
    nm.groups[0][0].push_back("None");
    nm.groups[1].resize(1);
    nm.groups[1][0] = sidNames;

    std::string b;
    w32(b, kVersionU21);
    w8(b, 0);
    w32(b, 0); // nto patched at end

    // struct FUnitModel
    wsec(b, "struct FUnitModel");
    w32(b, 1); // ucnt
    w16(b, 0); // arr(u32, u32)
    w8(b, 1);  // unit 0 present
    // unit_head:
    w32(b, 0);
    w8(b, 0);
    w8(b, 0);
    wzero(b, 12); // pos
    w32(b, 0);
    w32(b, 0);
    w64(b, 0);
    w32(b, 0);
    wzero(b, 16);
    w32(b, 0);
    w32(b, 0);
    w64(b, 0);
    w64(b, 0);
    wsid(b, 0); // "Player"
    w64(b, 0);
    for (int k = 0; k < 8; ++k)
        w32(b, 100 + k); // u148
    w16(b, 0);           // arr(u32)
    w32(b, 0);
    for (int k = 0; k < 14; ++k)
        w32(b, 0);
    w8(b, 0);
    w8(b, 0);
    w8(b, 0);
    w32(b, 0);
    wzero(b, 12);
    w32(b, 0);
    w8(b, 0);
    w64(b, 0);
    w32(b, 0);
    w32(b, 0);
    w16(b, 0); // arr(16B)
    for (int k = 0; k < 6; ++k)
        w32(b, 0);
    // stats_2c8: 23 u32 + 3 opt32(0)
    for (int k = 0; k < 23; ++k)
        w32(b, 0);
    for (int k = 0; k < 3; ++k)
        w8(b, 0);
    w8(b, 0);  // opt m8341a6
    w16(b, 0); // arr
    wsid(b, 0);
    w16(b, 0); // arr 0x60
    w16(b, 0); // arr fname
    wzero(b, 0x60);
    w8(b, 0);
    w32(b, 0);
    w32(b, 0);
    wsid(b, 0);
    // comps: 14 slots: 0x660,0x668,0x670,0x678,0x680,0x688,0x690,0x698,0x6a0,0x6a8,0x6b0,0x6b8,0x6c0,0x6c8
    // present: 0x668 (idx 1), 0x678 (idx 3), 0x6a8 (idx 9)
    for (int ci = 0; ci < 14; ++ci)
    {
        if (ci == 1) // 0x668
        {
            w8(b, 1);
            for (int e = 0; e < 7; ++e)
                w16(b, 0); // effects
            w32(b, 0);
            w8(b, 0);
            for (int k = 0; k < 20; ++k)
                w32(b, 0);
            w16(b, 0);
            w32(b, 0);
            w32(b, 0);
            w8(b, 0);
            w64(b, 0);
            w64(b, 0);
            w8(b, 0);
            w32(b, 0);
            w8(b, 0);
            w32(b, 0);
            w16(b, 0);
        }
        else if (ci == 3) // 0x678
        {
            w8(b, 1);
            w32(b, 0);
            for (int k = 0; k < 5; ++k)
                w8(b, 0);
            w8(b, 0); // opt32
            w32(b, 0);
            w32(b, 0);
            w8(b, 0);
            w8(b, 0);
            for (int k = 0; k < 4; ++k)
                w32(b, hand[k]);
            w32(b, kCont | 0u); // inv container 0
            for (int k = 0; k < 17; ++k)
            {
                w8(b, (uint8_t)k);
                w32(b, slotV[k]);
            }
        }
        else if (ci == 9) // 0x6a8
        {
            w8(b, 1);
            w32(b, 0);
            for (int k = 0; k < 4; ++k)
                wsid(b, quickIdx ? quickIdx[k] : 0);
            w8(b, 0);
        }
        else
        {
            w8(b, 0);
        }
    }
    // tail
    w8(b, 0);
    w8(b, 0);
    w8(b, 0);
    w8(b, 0);
    w8(b, 0);
    for (int k = 0; k < 5; ++k)
        w32(b, 0);
    wzero(b, 3);
    for (int k = 0; k < 7; ++k)
        w32(b, 0);
    w8(b, 0); // opt32
    wzero(b, 20);
    w32(b, 0);
    w8(b, 0);
    w8(b, 0);
    w16(b, 0);
    w16(b, 0);
    w16(b, 0);
    w32(b, 0);
    w8(b, 0);
    w8(b, 0);
    w8(b, 0);

    // struct FModelItem
    wsec(b, "struct FModelItem");
    w32(b, (uint32_t)items.size());
    for (const auto &it : items)
    {
        w8(b, 1);
        w8(b, 0); // no effects
        wsid(b, it.sidIdx);
        w16(b, it.gx);
        w16(b, it.gy);
        w32(b, it.owner);
        w32(b, it.count);
        w8(b, 0);   // b60
        w32(b, 10); // weight
        w8(b, 0);   // b41
        w8(b, 0);   // b40
        w8(b, 0);   // no item_data
        w32(b, 0);
        w32(b, 0);
    }

    // struct FModelItemContainer
    wsec(b, "struct FModelItemContainer");
    w32(b, 1); // ccnt
    w16(b, 0); // arr(u32, u32)
    w8(b, 1);  // cont 0 present
    w8(b, 0);
    wzero(b, 12);
    w32(b, 0);
    wsid(b, 0);
    w16(b, 0); // arr(sid)
    wsid(b, 0);
    w32(b, money);
    w32(b, 0);
    w16(b, (uint16_t)arr110.size());
    for (uint32_t v : arr110)
        w32(b, v);
    w16(b, (uint16_t)grid.size());
    for (const auto &g : grid)
    {
        w32(b, g.id);
        w16(b, g.x);
        w16(b, g.y);
    }
    w16(b, 8);
    w16(b, 10); // gw, gh
    w8(b, 0);
    w32(b, 0);
    w16(b, 0); // arr(sid)
    wzero(b, 12);
    w32(b, 0);
    w8(b, 0);
    w8(b, 0); // opt block
    w32(b, kNone);
    w32(b, 0);
    wzero(b, 16);
    w32(b, 0);
    w8(b, 0);
    w8(b, 0);

    // struct FModelGrenade
    wsec(b, "struct FModelGrenade");

    uint32_t nto = (uint32_t)b.size();
    b += nm.blob();
    std::memcpy(&b[5], &nto, 4);
    return b;
}

// Fails to compile when Char or Unit gains or loses a member: update the bindings, the pinned lists in
// coverage_tests() and the rows of s2m_savefile::coverage() together.
[[maybe_unused]] void member_count_guard(Char &c, Unit &u)
{
    [[maybe_unused]] auto &[pos, u148, inv, money, hand, slots, slotSids, quick, gw, gh, nArr, ids, items] = c;
    [[maybe_unused]] auto &[at, end, atPos, atU148, s668, e668, s678, e678, s6a8, e6a8, atHand, atInv, atSlots, sidT,
                            sidI, uU148, uHand, uInv, slotK, slotV, tape] = u;
}

std::set<std::string> split(const std::string &s)
{
    std::set<std::string> out;
    size_t p = 0;
    while (p <= s.size())
    {
        size_t e = s.find(',', p);
        if (e == std::string::npos)
            e = s.size();
        if (e > p)
            out.insert(s.substr(p, e - p));
        p = e + 1;
    }
    return out;
}

void coverage_tests()
{
    using Env = s2m_vault::meta::EnvPlayer;
    std::set<std::string> charM, unitData, unitLayout, contM, envM;
#define CH(m) ((void)&Char::m, charM.insert(#m))
#define UD(m) ((void)&Unit::m, unitData.insert(#m))
#define UL(m) ((void)&Unit::m, unitLayout.insert(#m))
#define CT(m) ((void)&Cont::m, contM.insert(#m))
#define EP(m) ((void)&Env::m, envM.insert(#m))
    CH(pos), CH(u148), CH(inv), CH(money), CH(hand), CH(slots), CH(slotSids), CH(quick), CH(gw), CH(gh), CH(nArr),
        CH(ids), CH(items);
    UD(sidT), UD(sidI), UD(u148), UD(hand), UD(inv), UD(slotK), UD(slotV);
    UL(at), UL(end), UL(atPos), UL(atU148), UL(s668), UL(e668), UL(s678), UL(e678), UL(s6a8), UL(e6a8), UL(atHand),
        UL(atInv), UL(atSlots), UL(tape);
    CT(money), CT(sidT), CT(sidI), CT(arr110), CT(grid), CT(gw), CT(gh);
    EP(x), EP(y), EP(z), EP(hp), EP(bleeding), EP(radiation), EP(hunger), EP(sleepiness), EP(thirst), EP(money),
        EP(active_hand_slot), EP(worn), EP(pack), EP(quick);
#undef CH
#undef UD
#undef UL
#undef CT
#undef EP
    check(charM.size() == 13 && unitData.size() + unitLayout.size() == 21,
          "coverage: pinned member lists match the struct sizes");

    std::map<std::string, std::set<std::string>> rows;
    std::set<std::string> seen;
    bool shaped = true, owners = true, dup = false, envOk = true;
    std::string bad;
    for (const FieldRule &r : coverage())
    {
        const std::string type = r.type;
        const std::set<std::string> ms = split(r.members);
        const std::set<std::string> by = split(r.carriedBy);
        if (ms.empty() || !r.why || !*r.why)
            shaped = false, bad = type + "." + r.members;
        if ((r.owner == Owner::carried) != !by.empty())
            owners = false, bad = type + "." + r.members;
        for (const auto &m : ms)
        {
            dup |= !seen.insert(type + "." + m).second;
            rows[type].insert(m);
        }
        for (const auto &e : by)
            if (!envM.count(e))
                envOk = false, bad = e;
    }
    check(shaped && owners,
          "coverage: every row has members and a reason; carried rows name their record fields, host rows do not: " +
              bad);
    check(!dup, "coverage: no member has two rows");
    check(envOk, "coverage: every carried-by name is a meta::EnvPlayer member: " + bad);
    check(rows["Char"] == charM, "coverage: rows for Char are exactly the members of Char");
    check(rows["Unit"] == unitData, "coverage: rows for Unit are exactly its data members (layout offsets excluded)");
    std::set<std::string> contRows = rows["Cont"];
    check(std::includes(contM.begin(), contM.end(), contRows.begin(), contRows.end()) && !contRows.empty(),
          "coverage: rows for Cont name real members");
    check(!rows["Region"].empty(), "coverage: skipped unit blocks are listed");
    bool quickRow = false;
    for (const FieldRule &r : coverage())
        quickRow |= std::string(r.type) == "Char" && std::string(r.members) == "quick" && r.owner == Owner::carried &&
                    std::string(r.carriedBy) == "quick";
    check(quickRow, "coverage: Char.quick is carried by the record's quick field");
}

void quick_tests()
{
    const std::vector<std::string> qs = {"Player", "Medkit", "Bandage", "Water", "AntiRad", ""};
    const uint16_t q0[4] = {1, 2, 3, 4};
    uint32_t hand[4] = {kNone, kNone, kNone, kNone};
    uint32_t slot[17];
    for (int k = 0; k < 17; ++k)
        slot[k] = kNone;
    const std::string base =
        make_save(qs, {{1, 1, 5, 2, kCont | 0u}}, {kItem | 0u}, {{kItem | 0u, 0, 0}}, 777, hand, slot, q0);
    const std::array<std::string, 4> orig = {"Medkit", "Bandage", "Water", "AntiRad"};
    std::array<std::string, 4> got;
    check(read_quick(base, got) && got == orig, "quick: read_quick returns the four slot sids");
    check(!read_quick(std::string("junk"), got), "quick: read_quick refuses a save that does not parse");

    auto diffs = [](const std::string &a, const std::string &b, size_t upTo) {
        std::vector<size_t> d;
        for (size_t i = 0; i < upTo && i < a.size() && i < b.size(); ++i)
            if (a[i] != b[i])
                d.push_back(i);
        return d;
    };

    {
        std::string raw = base, why;
        Parsed P = parse(raw, false);
        const std::array<std::string, 4> want = {"AntiRad", "Water", "", "Medkit"};
        bool ok = patch_quick(raw, P, want, why);
        check(ok && why == "patched" && std::string(quick_act(ok, why)) == "patched",
              "quick: slots already in the name table are rewritten: " + why);
        check(raw.size() == base.size() && u32at(raw, kOffNameTable) == P.names.nto,
              "quick: no name added, size and table offset unchanged");
        auto d = diffs(base, raw, P.names.nto);
        check(!d.empty() && d.front() >= P.unit.s6a8 + 4 && d.back() < P.unit.s6a8 + 16,
              "quick: only the twelve sid bytes of the quickslot component changed");
        Parsed back = parse(raw, false);
        Char c = character(raw, back);
        check(std::array<std::string, 4>{c.quick[0], c.quick[1], c.quick[2], c.quick[3]} == want && c.money == 777 &&
                  c.items.size() == 1,
              "quick: character() reads the new slots and the rest of the character is intact");
        std::string again;
        Parsed P2 = parse(raw, false);
        const std::string before = raw;
        check(patch_quick(raw, P2, want, again) && again == "unchanged" && raw == before &&
                  std::string(quick_act(true, again)) == "none",
              "quick: writing the same slots again changes nothing");
    }
    {
        std::string raw = base, why;
        Parsed P = parse(raw, false);
        const std::array<std::string, 4> want = {"Vodka", "Medkit", "Vodka", "Energetic"};
        check(patch_quick(raw, P, want, why) && why == "patched", "quick: slots missing from the name table: " + why);
        Parsed back = parse(raw, false);
        check(back.names.groups[1][0].size() == qs.size() + 2 &&
                  back.names.name(1, 0, (uint16_t)qs.size()) == "Vodka" &&
                  back.names.name(1, 0, (uint16_t)(qs.size() + 1)) == "Energetic",
              "quick: a repeated new name is added once, in order, at the end of its table");
        check(raw.size() == base.size() + 2 + 5 + 2 + 9 && back.names.nto == P.names.nto &&
                  raw.compare(back.names.nto, std::string::npos, back.names.blob()) == 0,
              "quick: the name table stays the tail of the save");
        auto d = diffs(base, raw, P.names.nto);
        check(!d.empty() && d.back() < P.unit.s6a8 + 16, "quick: nothing before the table changed but the slot sids");
        std::array<std::string, 4> rd;
        check(read_quick(raw, rd) && rd == want, "quick: read_quick returns what was written");
        Char c = character(raw, back);
        check(c.items.size() == 1 && c.items[0].sid == "Medkit" && c.money == 777,
              "quick: items still resolve against the grown table");
        std::string again;
        Parsed P2 = parse(raw, false);
        const std::string before = raw;
        check(patch_quick(raw, P2, want, again) && again == "unchanged" && raw == before,
              "quick: a second write with the same slots is a no-op");
    }
    {
        std::string raw = base, why;
        Parsed P = parse(raw, false);
        std::string broken = base;
        broken.back() = (char)(broken.back() ^ 1);
        const std::string keep = broken;
        const std::array<std::string, 4> want = {"Vodka", "Medkit", "Bandage", "Water"};
        bool ok = patch_quick(broken, P, want, why);
        check(!ok && broken == keep && why.find("tail") != std::string::npos &&
                  std::string(quick_act(ok, why)) == "fail",
              "quick: a name table that is not the tail refuses a name add and leaves the save alone: " + why);
        const std::array<std::string, 4> nul = {std::string("A\0B", 3), "Medkit", "Bandage", "Water"};
        ok = patch_quick(raw, P, nul, why);
        check(!ok && raw == base, "quick: a sid with a NUL byte is refused and the save is untouched: " + why);
        std::string typed = base;
        typed[P.unit.s6a8 + 4 + 3 * 2] = 1;
        const std::string typedKeep = typed;
        ok = patch_quick(typed, P, want, why);
        check(!ok && typed == typedKeep && why.rfind("layout", 0) == 0,
              "quick: a slot outside sid type group 0 is refused and the save is untouched: " + why);
        std::string typed2 = base;
        typed2[P.unit.s6a8 + 4] = 3;
        ok = patch_quick(typed2, P, orig, why);
        check(!ok && why.rfind("layout", 0) == 0,
              "quick: even a write of the same slots refuses a foreign type: " + why);
        std::string tiny = base.substr(0, P.unit.s6a8 + 8);
        ok = patch_quick(tiny, P, want, why);
        check(!ok && tiny.size() == P.unit.s6a8 + 8, "quick: a save cut inside the component is refused: " + why);
    }
}
} // namespace

int main()
{
    coverage_tests();
    quick_tests();
    const std::vector<std::string> sids = {
        "Player",         // 0
        "Gun_Lynx_SR",    // 1
        "GunViper_PP",    // 2
        "Quest_HostKey",  // 3
        "Quest_StaleKey", // 4
        "Bolt_Stock",     // 5
        "Medkit",         // 6
    };

    uint32_t hHand[4] = {kItem | 0u, kNone, kNone, kNone};
    uint32_t hSlot[17];
    for (int k = 0; k < 17; ++k)
        hSlot[k] = kNone;
    // Host has Gun_Lynx_SR (0) + Quest_HostKey (1)
    std::string hb = make_save(sids,
                               {
                                   {1, 1, 5, 2, kCont | 0u},
                                   {3, 1, 1, 1, kCont | 0u},
                               },
                               {kItem | 0u, kItem | 1u}, {{kItem | 0u, 0, 0}, {kItem | 1u, 0, 2}}, 50000, hHand, hSlot);

    uint32_t dHand[4] = {kItem | 0u, kItem | 2u, kNone,
                         kNone}; // hand[1] holds Bolt_Stock NOT in arr110/slotV and owner=kNone!
    uint32_t dSlot[17];
    for (int k = 0; k < 17; ++k)
        dSlot[k] = kNone;
    // Donor has GunViper_PP (0), Quest_StaleKey (1), Bolt_Stock (2, hand[1] only), Medkit (3)
    std::string db = make_save(sids,
                               {
                                   {2, 1, 3, 2, kCont | 0u},
                                   {4, 1, 1, 1, kCont | 0u},
                                   {5, 1, 1, 1, kNone},
                                   {6, 3, 1, 1, kCont | 0u},
                               },
                               {kItem | 0u, kItem | 1u, kItem | 3u},
                               {{kItem | 0u, 0, 0}, {kItem | 1u, 3, 0}, {kItem | 3u, 4, 0}}, 12345, dHand, dSlot);

    try
    {
        Parsed hP = parse(hb, false);
        Parsed dP = parse(db, true);
        Char hc = character(hb, hP);
        Char dc = character(db, dP);
        check(dc.items.size() == 4, "donor character collects hand[1] item (4 items)");

        Opt o;
        o.keepHostQuestItems = true;
        o.questSids = {"Quest_HostKey", "Quest_StaleKey"};
        Report rep;
        std::string out = splice(hb, hP, db, dP, o, rep);

        // Must re-parse cleanly (regression test for app32 vs app16 container header corruption)
        Parsed oP = parse(out, false);
        Char oc = character(out, oP);
        std::string why;
        check(same_char_spliced(oc, dc, hc, o.questSids, why),
              "keepHostQuestItems splice re-parses and matches same_char_spliced (" + why + ")");
        check(oP.unit.hand[1] != kNone, "donor hand[1] (Bolt_Stock) preserved across splice");

        bool hasHostQ = false, hasStaleQ = false, hasBolt = false;
        for (const auto &it : oc.items)
        {
            if (it.sid == "Quest_HostKey")
                hasHostQ = true;
            if (it.sid == "Quest_StaleKey")
                hasStaleQ = true;
            if (it.sid == "Bolt_Stock")
                hasBolt = true;
        }
        check(hasHostQ && !hasStaleQ, "host quest item kept and stale donor quest item stripped");
        check(hasBolt, "hand[1] Bolt_Stock present in spliced character");
        check(oc.money == 12345, "donor money preserved");
    }
    catch (const std::exception &e)
    {
        check(false, std::string("unexpected exception: ") + e.what());
    }

    {
        auto r = parse_expected("");
        check(!r && r.error().code == ParseErrCode::TooShort, "typed savefile: empty raw is TooShort");
    }
    {
        std::vector<uint8_t> frame(nola::tlv::kFrameHeaderBytes, 0);
        auto r = s2m_vault::meta::decode_envelope_expected(frame);
        check(!r && r.error().code == s2m_vault::meta::MetaErrCode::BadMagic,
              "typed envelope: zeroed magic is BadMagic");
    }
    {
        std::vector<uint8_t> frame(10, 0);
        auto r = s2m_vault::meta::decode_envelope_expected(frame);
        check(!r && r.error().code == s2m_vault::meta::MetaErrCode::TruncatedFrame,
              "typed envelope: short frame is TruncatedFrame");
    }
    {
        const std::vector<uint8_t> body{1, 2, 3, 4};
        const auto good = nola::tlv::pack_frame(body);
        auto badVer = good;
        badVer[4] = 0xFF;
        auto rVer = s2m_vault::meta::decode_envelope_expected(badVer);
        check(!rVer && rVer.error().code == s2m_vault::meta::MetaErrCode::UnsupportedVersion,
              "typed envelope: bad version is UnsupportedVersion");
        auto flipped = good;
        flipped.back() ^= 0xFF;
        auto rSum = s2m_vault::meta::decode_envelope_expected(flipped);
        check(!rSum && rSum.error().code == s2m_vault::meta::MetaErrCode::ChecksumMismatch,
              "typed envelope: flipped body byte is ChecksumMismatch");
        auto cut = good;
        cut.pop_back();
        auto rCut = s2m_vault::meta::decode_envelope_expected(cut);
        check(!rCut && rCut.error().code == s2m_vault::meta::MetaErrCode::TruncatedFrame,
              "typed envelope: one byte short is TruncatedFrame");
    }
    {
        auto r = x0::overlay::parse_nola_pak_meta_expected("");
        check(!r && r.error().code == x0::overlay::ParseErrCode::Empty, "typed pak meta: empty text is Empty");
    }
    {
        auto r = x0::overlay::parse_nola_pak_meta_expected("node_count=5\n");
        check(!r && r.error().code == x0::overlay::ParseErrCode::MissingRequired && r.error().detail == "pak_schema",
              "typed pak meta: missing pak_schema is MissingRequired");
    }
    {
        auto r = x0::overlay::parse_nola_pak_meta_expected("pak_schema=zzz\n");
        check(!r && r.error().code == x0::overlay::ParseErrCode::InvalidInt && r.error().detail == "pak_schema",
              "typed pak meta: non-integer pak_schema is InvalidInt");
    }
    {
        auto r = x0::overlay::parse_nola_pak_meta_expected("pak_schema=2\n");
        check(r.has_value() && r->schema == 2, "typed pak meta: valid pak_schema parses");
    }
    {
        auto r = x0::overlay::parse_nola_mod_pak_meta_expected("");
        check(!r && r.error().code == x0::overlay::ParseErrCode::Empty, "typed mod pak meta: empty text is Empty");
    }

    std::printf("%s %d/%d\n", g_ok == g_n ? "PASS" : "FAIL", g_ok, g_n);
    return g_ok == g_n ? 0 : 1;
}
