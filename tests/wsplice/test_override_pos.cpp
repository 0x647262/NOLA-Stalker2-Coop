#include "../../src/s2m_savefile.h"
#include "../../src/s2m_wsplice.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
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

std::string make_save(const std::vector<std::string> &sidNames, const float pos[3], const std::vector<SpecItem> &items,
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
    b.append(reinterpret_cast<const char *>(pos), 12);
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
    for (int k = 0; k < 23; ++k)
        w32(b, 0);
    for (int k = 0; k < 3; ++k)
        w8(b, 0);
    w8(b, 0);
    w16(b, 0);
    wsid(b, 0);
    w16(b, 0);
    w16(b, 0);
    wzero(b, 0x60);
    w8(b, 0);
    w32(b, 0);
    w32(b, 0);
    wsid(b, 0);
    // comps: 0x668 (idx 1), 0x678 (idx 3), 0x6a8 (idx 9)
    for (int ci = 0; ci < 14; ++ci)
    {
        if (ci == 1)
        {
            w8(b, 1);
            for (int e = 0; e < 7; ++e)
                w16(b, 0);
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
        else if (ci == 3)
        {
            w8(b, 1);
            w32(b, 0);
            for (int k = 0; k < 5; ++k)
                w8(b, 0);
            w8(b, 0);
            w32(b, 0);
            w32(b, 0);
            w8(b, 0);
            w8(b, 0);
            for (int k = 0; k < 4; ++k)
                w32(b, hand[k]);
            w32(b, kCont | 0u);
            for (int k = 0; k < 17; ++k)
            {
                w8(b, (uint8_t)k);
                w32(b, slotV[k]);
            }
        }
        else if (ci == 9)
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
    w8(b, 0);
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
        w8(b, 0);
        wsid(b, it.sidIdx);
        w16(b, it.gx);
        w16(b, it.gy);
        w32(b, it.owner);
        w32(b, it.count);
        w8(b, 0);
        w32(b, 10);
        w8(b, 0);
        w8(b, 0);
        w8(b, 0);
        w32(b, 0);
        w32(b, 0);
    }

    // struct FModelItemContainer
    wsec(b, "struct FModelItemContainer");
    w32(b, 1);
    w16(b, 0);
    w8(b, 1);
    w8(b, 0);
    wzero(b, 12);
    w32(b, 0);
    wsid(b, 0);
    w16(b, 0);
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
    w16(b, 10);
    w8(b, 0);
    w32(b, 0);
    w16(b, 0);
    wzero(b, 12);
    w32(b, 0);
    w8(b, 0);
    w8(b, 0);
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

bool pos_eq(const float a[3], const float b[3])
{
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

s2m_wsplice::Codec identity_codec()
{
    s2m_wsplice::Codec c;
    c.dec = [](const std::string &st, uint32_t rs, std::string &raw, std::string &err) -> bool {
        if (st.size() != rs)
        {
            err = "identity size";
            return false;
        }
        raw = st;
        return true;
    };
    c.enc = [](const std::string &raw, std::string &st, std::string &) -> bool {
        st = raw;
        return true;
    };
    return c;
}
} // namespace

int main()
{
    // 1. patch_pos bounds & little-endian encoding tests (vector<uint8_t> and string)
    {
        const float p[3] = {1234.5f, -5678.25f, 91.75f};
        std::vector<uint8_t> v(20, 0xAA);
        check(!patch_pos(v, 0, p), "patch_pos(vec) rejects atPos == 0");
        check(!patch_pos(v, 9, p), "patch_pos(vec) rejects atPos + 12 > size");
        check(!patch_pos(v, (std::numeric_limits<size_t>::max)() - 4, p), "patch_pos(vec) rejects overflow atPos");
        check(!patch_pos(v, 4, nullptr), "patch_pos(vec) rejects null xyz");
        check(patch_pos(v, 4, p), "patch_pos(vec) accepts valid in-bounds atPos");
        float back[3] = {};
        std::memcpy(back, &v[4], 12);
        check(pos_eq(back, p) && v[3] == 0xAA && v[16] == 0xAA,
              "patch_pos(vec) writes exact float[3] without clobbering neighbors");

        std::string s(20, '\x55');
        check(!patch_pos(s, 0, p), "patch_pos(str) rejects atPos == 0");
        check(!patch_pos(s, 9, p), "patch_pos(str) rejects atPos + 12 > size");
        check(patch_pos(s, 4, p), "patch_pos(str) accepts valid in-bounds atPos");
        std::memcpy(back, &s[4], 12);
        check(pos_eq(back, p) && (uint8_t)s[3] == 0x55 && (uint8_t)s[16] == 0x55,
              "patch_pos(str) writes exact float[3] without clobbering neighbors");
    }

    const std::vector<std::string> sids = {
        "Player",        // 0
        "Gun_Lynx_SR",   // 1
        "GunViper_PP",   // 2
        "Quest_HostKey", // 3
        "Medkit",        // 4
    };
    const float hostPos[3] = {1000.5f, -2000.25f, 300.75f};
    const float donorPos[3] = {9000.0f, 8000.0f, 700.0f};

    uint32_t hHand[4] = {kItem | 0u, kNone, kNone, kNone};
    uint32_t hSlot[17];
    for (int k = 0; k < 17; ++k)
        hSlot[k] = kNone;
    std::string hb = make_save(sids, hostPos, {{1, 1, 5, 2, kCont | 0u}, {3, 1, 1, 1, kCont | 0u}},
                               {kItem | 0u, kItem | 1u}, {{kItem | 0u, 0, 0}, {kItem | 1u, 0, 2}}, 50000, hHand, hSlot);

    uint32_t dHand[4] = {kItem | 0u, kNone, kNone, kNone};
    uint32_t dSlot[17];
    for (int k = 0; k < 17; ++k)
        dSlot[k] = kNone;
    std::string db = make_save(sids, donorPos, {{2, 1, 3, 2, kCont | 0u}, {4, 3, 1, 1, kCont | 0u}},
                               {kItem | 0u, kItem | 1u}, {{kItem | 0u, 0, 0}, {kItem | 1u, 3, 0}}, 12345, dHand, dSlot);

    try
    {
        Parsed hP = parse(hb, false);
        Parsed dP = parse(db, true);
        Char hc = character(hb, hP);
        Char dc = character(db, dP);
        check(pos_eq(hc.pos, hostPos), "synthetic host save parses initial hostPos");
        check(pos_eq(dc.pos, donorPos), "synthetic donor save parses initial donorPos");

        // 2. splice() baseline: keepPos=true / keepPos=false without overridePos
        {
            Opt o;
            o.keepPos = true;
            Report rep;
            std::string out = splice(hb, hP, db, dP, o, rep);
            Char oc = character(out, parse(out, false));
            std::string why;
            check(pos_eq(oc.pos, hostPos) && same_char(oc, dc, why),
                  "splice(keepPos=true, no override) keeps hostPos and passes same_char (" + why + ")");
        }
        {
            Opt o;
            o.keepPos = false;
            Report rep;
            std::string out = splice(hb, hP, db, dP, o, rep);
            Char oc = character(out, parse(out, false));
            std::string why;
            check(pos_eq(oc.pos, donorPos) && same_char(oc, dc, why),
                  "splice(keepPos=false, no override) keeps donorPos and passes same_char (" + why + ")");
        }

        // 3. splice() with overridePos (both keepPos=true and keepPos=false, plus keepHostQuestItems)
        {
            const float livePos[3] = {4242.5f, -1337.25f, 512.0f};
            Opt o;
            o.keepPos = true;
            o.hasOverridePos = true;
            std::memcpy(o.overridePos, livePos, sizeof livePos);
            Report rep;
            std::string out = splice(hb, hP, db, dP, o, rep);
            Char oc = character(out, parse(out, false));
            std::string why;
            check(pos_eq(oc.pos, livePos) && same_char(oc, dc, why),
                  "splice(keepPos=true, overridePos) writes livePos and passes same_char (" + why + ")");
        }
        {
            const float livePos[3] = {-777.5f, 888.125f, 99.5f};
            Opt o;
            o.keepPos = false;
            o.hasOverridePos = true;
            std::memcpy(o.overridePos, livePos, sizeof livePos);
            Report rep;
            std::string out = splice(hb, hP, db, dP, o, rep);
            Char oc = character(out, parse(out, false));
            std::string why;
            check(pos_eq(oc.pos, livePos) && same_char(oc, dc, why),
                  "splice(keepPos=false, overridePos) writes livePos and passes same_char (" + why + ")");
        }
        {
            const float livePos[3] = {111.25f, 222.5f, 333.75f};
            Opt o;
            o.keepPos = true;
            o.keepHostQuestItems = true;
            o.questSids = {"Quest_HostKey"};
            o.hasOverridePos = true;
            std::memcpy(o.overridePos, livePos, sizeof livePos);
            Report rep;
            std::string out = splice(hb, hP, db, dP, o, rep);
            Char oc = character(out, parse(out, false));
            std::string why;
            check(pos_eq(oc.pos, livePos) && same_char_spliced(oc, dc, hc, o.questSids, why),
                  "splice(keepHostQuestItems + overridePos) writes livePos and passes same_char_spliced (" + why + ")");
        }

        // 4. s2m_wsplice::run_raw() in fresh=true mode (hostinvsave=1) and fresh=false mode
        auto codec = identity_codec();
        std::string wf = file_wrap(hb, (uint32_t)hb.size());
        {
            s2m_wsplice::Opt o;
            o.strip = false;
            s2m_wsplice::Out out;
            std::string raw, err;
            bool ok = s2m_wsplice::run_raw(db, wf, codec, o, true, out, raw, err);
            Char oc = character(raw, parse(raw, false));
            check(ok && pos_eq(oc.pos, hostPos) && oc.money == 50000,
                  "wsplice::run_raw(fresh=true, no override) keeps hostPos & host money (" + err + ")");
        }
        {
            const float livePos[3] = {12345.5f, -67890.25f, 420.125f};
            s2m_wsplice::Opt o;
            o.strip = false;
            o.hasOverridePos = true;
            std::memcpy(o.overridePos, livePos, sizeof livePos);
            s2m_wsplice::Out out;
            std::string raw, err;
            bool ok = s2m_wsplice::run_raw(db, wf, codec, o, true, out, raw, err);
            Char oc = character(raw, parse(raw, false));
            check(ok && pos_eq(oc.pos, livePos) && oc.money == 50000 && oc.items.size() == 2,
                  "wsplice::run_raw(fresh=true, overridePos) patches live host pos in hostinvsave=1 path (" + err +
                      ")");
        }
        {
            const float livePos[3] = {55555.0f, 66666.5f, -123.75f};
            s2m_wsplice::Opt o;
            o.strip = false;
            o.keepPos = true;
            o.hasOverridePos = true;
            std::memcpy(o.overridePos, livePos, sizeof livePos);
            s2m_wsplice::Out out;
            std::string raw, err;
            bool ok = s2m_wsplice::run_raw(db, wf, codec, o, false, out, raw, err);
            Char oc = character(raw, parse(raw, false));
            check(ok && pos_eq(oc.pos, livePos) && oc.money == 12345 && oc.items.size() == 2,
                  "wsplice::run_raw(fresh=false, overridePos) patches live host pos in splice path (" + err + ")");
        }

        // 5. quickslots written into the host-player world; spliced saves keep the donor's own
        {
            const float livePos[3] = {321.5f, -654.25f, 98.125f};
            s2m_wsplice::Opt o;
            o.strip = false;
            o.hasOverridePos = true;
            std::memcpy(o.overridePos, livePos, sizeof livePos);
            o.hasQuick = true;
            o.quick = {"Medkit", "", "Bandage", "Medkit"};
            s2m_wsplice::Out out;
            std::string raw, err;
            bool ok = s2m_wsplice::run_raw(db, wf, codec, o, true, out, raw, err);
            std::array<std::string, 4> rq;
            Char oc = character(raw, parse(raw, false));
            check(ok && out.quickAct == "patched" && read_quick(raw, rq) && rq == o.quick,
                  "wsplice::run_raw(fresh=true, quick) writes the record's quickslots (" + out.quickAct + " " +
                      out.quickWhy + " " + err + ")");
            check(ok && pos_eq(oc.pos, livePos) && oc.money == 50000 && oc.items.size() == 2,
                  "wsplice::run_raw(fresh=true, quick) keeps the position patch and the host character");
            std::string raw2;
            s2m_wsplice::Out out2;
            o.quick = {"Player", "Player", "Player", "Player"};
            ok = s2m_wsplice::run_raw(db, wf, codec, o, true, out2, raw2, err);
            check(ok && out2.quickAct == "none" && out2.quickWhy == "unchanged" && raw2.size() < raw.size(),
                  "wsplice::run_raw(fresh=true, quick equal to the world's) reports none and adds no names");
        }
        {
            s2m_wsplice::Opt o;
            o.strip = false;
            o.hasQuick = true;
            o.quick = {"Medkit", "Medkit", "Medkit", "Medkit"};
            s2m_wsplice::Out out;
            std::string raw, err;
            bool ok = s2m_wsplice::run_raw(db, wf, codec, o, false, out, raw, err);
            std::array<std::string, 4> rq;
            check(ok && out.quickAct.empty() && read_quick(raw, rq) &&
                      rq == std::array<std::string, 4>{"Player", "Player", "Player", "Player"},
                  "wsplice::run_raw(fresh=false, quick) leaves the donor's own quickslots (" + err + ")");
        }
    }
    catch (const std::exception &e)
    {
        check(false, std::string("unexpected exception: ") + e.what());
    }

    std::printf("%s %d/%d\n", g_ok == g_n ? "PASS" : "FAIL", g_ok, g_n);
    return g_ok == g_n ? 0 : 1;
}
