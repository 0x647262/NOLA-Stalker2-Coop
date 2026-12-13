#include "../../src/s2x_istate.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace s2x_is;

namespace
{
int g_fail = 0, g_ok = 0;
void check(bool c, const char *what)
{
    if (c)
        ++g_ok;
    else
    {
        ++g_fail;
        std::printf("FAIL %s\n", what);
    }
}
IState mk(const std::string &sid, float dur)
{
    IState s;
    s.sid = sid;
    s.hasDur = true;
    s.dur = durOf(dur);
    return s;
}
IState full()
{
    IState s = mk("GunAK74_ST", 0.35f);
    s.upg = {"Upg_B", "Upg_A"};
    s.att = {"Scope_PSO", "GunAK74_MagExt"};
    s.hasAmmo = true;
    s.rounds = 17;
    s.ammo = "Ammo_545x39";
    s.ext = {{'c', "3f800000"}, {'z', "2"}};
    return s;
}
// A fully upgraded exoskeleton armor: 23 upgrades of the longest real name length (the shipped data's longest
// upgrade set is 23 names, 1334 characters), some of them installed and the rest only owned.
IState maxArmor()
{
    IState s = mk("HeavyExoskeleton_Monolith_Armor", 0.5f);
    for (int i = 0; i < 23; ++i)
    {
        s.upg.push_back("HeavyExoskeleton_Monolith_Armor_Upgrade_Branch_Left_Tier_" + std::to_string(10 + i));
    }
    s.ext = {{'f', "1"}};
    return s;
}
// A weapon with every aspect the game reports: installed and owned upgrades, attachments, ammo type and count,
// a fire mode, the block record and the flag.
IState fullWeapon()
{
    IState s = mk("GunAK74_ST", 0.35f);
    s.upg = {"GunAK74_Upgrade_Barrel_1", "GunAK74_Upgrade_Body_1", "GunAK74_Upgrade_Handguard_2"};
    s.att = {"AK74_DefaultMuz", "GunAK74_MagDefault", "RU_X4Scope_1"};
    s.hasAmmo = true;
    s.rounds = 17;
    s.ammo = "t1c4";
    s.ext = {{'f', "1"},
             {'k', "GunAK74_Blk.0102030405060708.0a0b"},
             {'m', "3"},
             {'o', "GunAK74_Upgrade_Barrel_2.GunAK74_Upgrade_Stock_1"}};
    return s;
}
Inst in(uint32_t uid, long long n, const IState &s)
{
    Inst i;
    i.uid = uid;
    i.n = n;
    i.st = s;
    return i;
}
} // namespace

int main()
{
    IState f = full();
    std::string e = enc(f);
    check(e == "d3eb33333~uUpg_A.Upg_B~aScope_PSO.GunAK74_MagExt~r17.Ammo_545x39~c3f800000~z2", "enc of every aspect");
    IState g;
    g.sid = f.sid;
    check(dec(e, g) && same(f, g), "dec round trip of every aspect");
    check(g.hasDur && durF(g.dur) == 0.35f, "durability bits exact");
    check(g.upg.size() == 2 && g.att.size() == 2 && g.att[0] == "Scope_PSO", "upgrades and attach order");
    check(g.hasAmmo && g.rounds == 17 && g.ammo == "Ammo_545x39", "loaded ammo and type");
    check(g.ext.size() == 2 && g.ext[0].first == 'c' && g.ext[1].second == "2", "other aspects kept as ext");

    IState p;
    p.sid = "Medkit";
    check(p.plain() && enc(p).empty(), "plain item encodes empty");
    IState p2;
    check(decSid("Medkit=", p2) && p2.sid == "Medkit" && p2.plain(), "plain sid round trip");

    IState z = mk("GunPM_HG", 1.0f);
    z.hasAmmo = true;
    z.rounds = 0;
    IState z2;
    z2.sid = z.sid;
    check(dec(enc(z), z2) && same(z, z2) && z2.ammo.empty(), "empty magazine round trip");

    std::vector<IState> L = {f, mk("GunAK74_ST", 0.9f), p};
    std::string le = encList(L);
    std::vector<IState> L2;
    check(decList(le, L2) && L2.size() == 3 && same(L2[0], f) && same(L2[1], L[1]) && L2[2].plain(), "list round trip");
    check(textOk(le) && le.find_first_of("|#:; \t") == std::string::npos, "list text is safe for keys");

    std::vector<IState> big;
    for (int i = 0; i < 40; ++i)
        big.push_back(f);
    std::string be = encList(big);
    check(be.size() <= kMaxText, "list is bounded");
    std::vector<IState> bd;
    check(decList(be, bd) && !bd.empty() && bd.size() < 40, "bounded list still decodes");
    std::string longText(kMaxText + 1, 'a');
    IState lt;
    check(!dec(longText, lt) && !textOk(longText), "text past the cap is rejected");

    // Every aspect of an item survives the text form: condition, installed and owned upgrades, attachments, ammo
    // type and count, fire mode, block record and flag, and nothing in the text collides with the record framing.
    {
        IState w = fullWeapon();
        std::string t = encSid(w);
        IState r;
        check(decSid(t, r) && same(w, r), "weapon state round trip");
        check(r.hasDur && r.dur == w.dur && r.rounds == 17 && r.ammo == "t1c4", "condition and ammo survive");
        check(r.upg == w.upg && r.att == w.att && r.ext == w.ext, "upgrades, attachments and ext survive in order");
        check(t.find_first_of("|;#: \t") == std::string::npos, "item text never holds a record separator");

        IState a = maxArmor();
        std::string at = encSid(a);
        IState ar;
        check(at.size() > kLegacyMaxText && at.size() <= kMaxText,
              "a fully upgraded armor is past the old cap, inside the new");
        check(decSid(at, ar) && same(a, ar), "fully upgraded armor round trip");
    }

    // A build with the old cap refuses the long item whole and nothing else.
    {
        IState keep;
        keep.sid = "Keep";
        IState a = maxArmor();
        IState w = fullWeapon();
        check(!decSid(encSid(a), keep, kLegacyMaxText) && keep.sid == "Keep",
              "old cap refuses a long item, output untouched");
        IState r;
        check(decSid(encSid(w), r, kLegacyMaxText) && same(w, r), "old cap still reads an ordinary weapon");

        std::vector<IState> small = {w, mk("GunPM_HG", 0.5f)};
        std::string sl = encList(small);
        std::vector<IState> o1, o2;
        check(decList(sl, o1, kLegacyMaxText) && decList(sl, o2) && o1.size() == 2 && o2.size() == 2,
              "a short list reads the same under both caps");
        // encList never emits this (a list past the old cap would be refused whole by an older build); the text is
        // built by hand to show what such a list does to a reader with the old cap.
        std::string ml = encSid(w) + "," + encSid(a);
        std::vector<IState> n1, o3;
        check(decList(ml, n1) && n1.size() == 2 && same(n1[1], a), "new cap reads a list with a long item");
        check(!decList(ml, o3, kLegacyMaxText) && o3.empty(), "old cap refuses the whole long list and yields nothing");
        std::vector<IState> viaEnc = {w, a};
        check(encList(viaEnc).size() <= kLegacyMaxText, "encList keeps a wire list inside the old cap");
        // The caller pattern of every list reader is: failed decode means no states, never partial states.
        std::vector<IState> after = {w};
        check(decList(encList(after), o3, kLegacyMaxText) && o3.size() == 1, "the next list is unaffected");
    }

    // Entries that do not fit are counted, never dropped silently.
    {
        std::vector<IState> five(5, fullWeapon());
        size_t dropped = 99;
        std::string e = encList(five, &dropped);
        std::vector<IState> back;
        check(e.size() <= kLegacyMaxText && dropped > 0 && dropped < 5 && decList(e, back) &&
                  back.size() == 5 - dropped,
              "overflow is counted");
        // What goes on the wire is read by a build with the old cap and keeps the leading states.
        std::vector<IState> oldBack;
        check(decList(e, oldBack, kLegacyMaxText) && oldBack.size() == 5 - dropped && same(oldBack[0], fullWeapon()) &&
                  same(oldBack.back(), fullWeapon()),
              "a wire list is read whole under the old cap, leading states kept");
        std::vector<IState> armors = {fullWeapon(), maxArmor(), fullWeapon()};
        std::string ae = encList(armors, &dropped);
        std::vector<IState> aback;
        check(dropped == 2 && decList(ae, aback, kLegacyMaxText) && aback.size() == 1,
              "an item past the list cap ends the list; the states before it are kept");
        std::vector<IState> two = {fullWeapon(), mk("GunPM_HG", 0.5f)};
        check(!encList(two, &dropped).empty() && dropped == 0, "a list that fits reports no drops");
        std::vector<IState> none;
        check(encList(none, &dropped).empty() && dropped == 0, "an empty list reports no drops");
        std::vector<IState> huge = {maxArmor()};
        huge[0].upg.resize(48, std::string(96, 'x'));
        check(encList(huge, &dropped).empty() && dropped == 1, "an item past the cap by itself is counted, not cut");
    }

    IState bad;
    check(!dec("d123", bad), "short durability rejected");
    check(!dec("r17", bad), "ammo without type separator rejected");
    check(!dec("x|y", bad), "unsafe char rejected");
    check(!dec("d3eb33333~d3eb33333", bad), "double durability rejected");
    std::vector<IState> L3;
    check(!decList("A=d3eb33333,", L3), "empty list entry rejected");
    check(!decSid("Bad Sid=", bad), "bad sid rejected");

    IState f2 = f;
    f2.upg = {"Upg_A", "Upg_B"};
    check(same(f, f2), "upgrade order does not matter");
    IState f3 = f;
    f3.dur = durOf(0.36f);
    check(!same(f, f3), "different durability differs");
    IState f4 = f;
    f4.rounds = 16;
    check(!same(f, f4), "different ammo differs");

    std::vector<Inst> have = {in(1, 1, mk("GunAK74_ST", 0.9f)), in(2, 1, f), in(3, 1, mk("GunAK74_ST", 0.6f))};
    std::vector<bool> used(3, false);
    check(pick(f, have, used) == 1, "pick finds the exact instance");
    check(pick(mk("GunAK74_ST", 0.88f), have, used) == 0, "pick finds the closest durability");
    used[1] = true;
    check(pick(f, have, used) != 1, "pick skips used");
    check(pick(mk("Other", 1.0f), have, used) == -1, "pick never crosses SID");

    std::vector<long long> left = {1, 1, 1};
    check(pickRm(mk("GunAK74_ST", 0.6f), have, left) == 2 && left[2] == 0, "take removes the exact instance");
    check(pickRm(mk("GunAK74_ST", 0.6f), have, left) != 2, "take does not reuse a removed instance");

    IState plainAk;
    plainAk.sid = "GunAK74_ST";
    std::vector<Inst> h2 = {in(10, 1, mk("GunAK74_ST", 0.6f)), in(11, 2, plainAk)};
    Plan pl =
        plan({f, mk("GunAK74_ST", 0.6f), mk("GunAK74_ST", 0.2f), mk("GunAK74_ST", 0.1f), mk("GunAK74_ST", 0.05f)}, h2);
    check(pl.keep.size() == 1 && pl.keep[0] == 0, "plan keeps the exact instance");
    check(pl.apply.size() == 2 && pl.apply[0].first == 1 && pl.apply[1].first == 1,
          "plan applies state to default units first");
    check(pl.create.size() == 2, "plan creates what has no item");
    check(pl.left[0] == 0 && pl.left[1] == 0, "plan uses every unit once");

    std::vector<long long> l2 = {1, 3};
    std::vector<Inst> h3 = {in(20, 1, mk("GunAK74_ST", 0.6f)), in(21, 3, plainAk)};
    check(pickSpare("GunAK74_ST", h3, l2) == 1 && l2[1] == 2, "spare prefers the default stack");

    std::vector<IState> a = {f, mk("GunAK74_ST", 0.9f), mk("GunAK74_ST", 0.9f)};
    std::vector<IState> b = {mk("GunAK74_ST", 0.9f)};
    check(minus(a, b).size() == 2 && common(a, b).size() == 1, "multiset minus and common");
    check(ofSid(a, "GunAK74_ST").size() == 3 && ofSid(a, "X").empty(), "of sid");
    check(expand({in(1, 3, plainAk), in(2, 1, f)}, true).size() == 1 && expand({in(1, 3, plainAk)}, false).size() == 3,
          "expand");

    check(show(f) ==
              "GunAK74_ST dur=0.3500 upg=Upg_A.Upg_B att=Scope_PSO.GunAK74_MagExt ammo=17xAmmo_545x39 c=3f800000 z=2",
          "show");

    // Altered-item dynamic state rides on optional ext tokens; text without them is unchanged.
    {
        IState b2;
        b2.sid = "AArtifactWeirdBolt";
        Altered none = alteredOf(b2);
        check(!none.hasCharge && !none.hasBloom && !none.hasWeight, "altered state absent by default");
        check(encSid(b2) == "AArtifactWeirdBolt=", "altered-free text carries no token");

        Altered a2;
        a2.hasCharge = true;
        a2.charge = kBoltChargeMax;
        a2.hasBloom = true;
        a2.bloom = kFlowerBloomMaxS;
        a2.hasWeight = true;
        a2.weightG = kBallWeightMaxG;
        alteredSet(b2, a2);
        check(enc(b2) == "q300~b7200~w7500", "altered tokens encode in stable order");
        IState br;
        br.sid = b2.sid;
        check(dec(enc(b2), br) && same(b2, br), "altered tokens round trip");
        Altered ar = alteredOf(br);
        check(ar.hasCharge && ar.charge == 300 && ar.hasBloom && ar.bloom == 7200 && ar.hasWeight && ar.weightG == 7500,
              "altered values decode");

        IState w = f;
        alteredSet(w, a2);
        IState wr;
        wr.sid = w.sid;
        check(dec(enc(w), wr) && same(w, wr) && wr.rounds == 17 && alteredOf(wr).bloom == 7200,
              "altered tokens coexist with the other aspects");

        alteredSet(b2, Altered{});
        check(encSid(b2) == "AArtifactWeirdBolt=" && !same(b2, br), "clearing altered tokens restores legacy text");

        IState bad2;
        bad2.sid = "AArtifactWeirdBall";
        bad2.ext = {{kExtBallWeight, "8000"}, {kExtBoltCharge, "301"}, {kExtFlowerBloom, "72x0"}};
        Altered ab = alteredOf(bad2);
        check(!ab.hasWeight && !ab.hasCharge && !ab.hasBloom, "out-of-range or malformed altered tokens are unknown");
        bad2.ext = {{kExtBallWeight, "499"}, {kExtBoltCharge, "0"}, {kExtFlowerBloom, "0"}};
        ab = alteredOf(bad2);
        check(!ab.hasWeight && ab.hasCharge && ab.charge == 0 && ab.hasBloom && ab.bloom == 0,
              "altered lower bounds: weight floor rejected, zero charge and zero bloom accepted");
        bad2.ext = {{kExtBallWeight, "500"}, {kExtBoltCharge, "q7"}};
        ab = alteredOf(bad2);
        check(ab.hasWeight && ab.weightG == 500 && !ab.hasCharge, "altered weight floor accepted");

        bad2.ext = {{kExtBallWeight, "1234"}};
        check(dec(enc(bad2), bad2) && alteredOf(bad2).weightG == 1234,
              "altered token survives a real encode/decode cycle");
    }

    std::printf("istate: %d ok, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
