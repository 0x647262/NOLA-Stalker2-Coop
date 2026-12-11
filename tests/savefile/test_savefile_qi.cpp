#include "../../src/s2m_savefile.h"
#include "../../src/s2m_vault_meta.h"
#include "../../src/s2x_overlay_logic.h"

#include <cstdio>
#include <cstring>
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
                      const uint32_t hand[4], const uint32_t slotV[17])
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
                wsid(b, 0);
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
} // namespace

int main()
{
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
