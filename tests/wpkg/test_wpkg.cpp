#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "s2m_wpkg.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using namespace s2m_wpkg;

static int fails = 0, passes = 0;

static void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    ok ? ++passes : ++fails;
}

static std::string rd(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

static void wr(const fs::path &p, const std::string &d)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(d.data(), (std::streamsize)d.size());
}

static int count_pkgs(const fs::path &dir)
{
    int n = 0;
    if (!fs::exists(dir))
        return 0;
    for (auto &e : fs::directory_iterator(dir))
        if (e.path().extension() == ".pkg")
            ++n;
    return n;
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::printf("usage: test_wpkg <test .sav file>\n");
        return 2;
    }
    std::string sav = rd(argv[1]);
    check(sav.size() > 1024, "test save readable (" + std::to_string(sav.size()) + " B)");

    check(world_id(1760000000000LL) == "91760000000000", "world_id of a 13-digit wall clock");
    check(world_id(5) == "90000000000005", "world_id pads to 14 digits");
    check(is_world_id("91760000000000"), "is_world_id accepts a world id");
    check(!is_world_id("1760000000000"), "is_world_id refuses a join id");
    check(!is_world_id("81760000000000"), "is_world_id refuses a leading 8");
    check(!is_world_id("9176000000000x"), "is_world_id refuses a non-digit");

    Pkg a;
    a.id = "91760000000001";
    a.guid = "0123456789ABCDEF0123456789ABCDEF";
    a.cid = "camp1";
    a.kh = 2;
    a.hs = 7;
    a.own = "p_ab12";
    a.ap = "#S2CA 1 camp1\nW\tcamp1\n2\tQ1\n";
    a.data = std::string("\x01\x02\x00\x03payload", 11);
    Pkg b;
    std::string e;
    {
        e.clear();
        bool r = parse(pack(a), b, e) && b.id == a.id && b.guid == a.guid && b.cid == a.cid && b.kh == 2 && b.hs == 7 &&
                 b.own == a.own && b.ap == a.ap && b.data == a.data && !b.hasHostPos;
        check(r, "pack/parse round trip with hs and own " + e);
    }
    {
        auto r = parse_expected(pack(a));
        check(r.has_value() && r->id == a.id && r->data == a.data, "typed: packed package parses to Pkg");
    }
    {
        auto r = parse_expected("");
        check(!r && r.error().code == ParseErrCode::MissingHeader, "typed: empty blob is MissingHeader");
    }
    {
        std::string truncated = pack(a);
        truncated.pop_back();
        auto r = parse_expected(truncated);
        check(!r && r.error().code == ParseErrCode::SizeMismatch, "typed: truncated package is SizeMismatch");
    }
    {
        Pkg hp = a;
        hp.hasHostPos = true;
        hp.hostPos[0] = 405123.5f;
        hp.hostPos[1] = -540200.0f;
        hp.hostPos[2] = 1234.5f;
        std::string blob = pack(hp);
        Pkg hpb;
        e.clear();
        bool r = blob.find(" hpos=405123.5,-540200.0,1234.5") != std::string::npos && parse(blob, hpb, e) &&
                 hpb.hasHostPos && std::fabs(hpb.hostPos[0] - 405123.5f) < 0.2f &&
                 std::fabs(hpb.hostPos[1] + 540200.0f) < 0.2f && std::fabs(hpb.hostPos[2] - 1234.5f) < 0.2f &&
                 hpb.data == a.data;
        check(r, "pack/parse round trip with optional host_pos " + e);
    }
    {
        std::string blob = pack(a);
        size_t nl = blob.find('\n');
        blob.insert(nl, " hpos=bad,val,1");
        Pkg hpb;
        e.clear();
        bool r = parse(blob, hpb, e) && !hpb.hasHostPos && hpb.data == a.data;
        check(r, "malformed hpos is ignored cleanly without failing parse " + e);
    }
    Pkg o = a;
    o.hs = -1;
    o.own.clear();
    Pkg ob;
    std::string op = pack(o);
    {
        e.clear();
        bool r = op.find(" hs=") == std::string::npos && parse(op, ob, e) && ob.hs == -1 && ob.own.empty() &&
                 ob.data == a.data;
        check(r, "old join package has no hs and parses as hs=-1");
    }
    std::string bad = pack(a);
    bad.back() ^= 1;
    {
        e.clear();
        bool r = !parse(bad, b, e) && e == "save hash does not match";
        check(r, "parse refuses a changed save byte");
    }

    // Optional camp (CampaignsSave.sav) + newestGuid round-trip, hash check, and legacy compatibility
    {
        Pkg c = a;
        c.newestGuid = "FEDCBA9876543210FEDCBA9876543210";
        c.camp = std::string("CAMP\x00\x01\x02\xffIDX_BYTES_123456", 24);
        std::string blob = pack(c);
        Pkg cb;
        e.clear();
        bool r = blob.find(" newest=" + c.newestGuid) != std::string::npos &&
                 blob.find(" camp=24 camphash=") != std::string::npos && parse(blob, cb, e) &&
                 cb.newestGuid == c.newestGuid && cb.camp == c.camp && cb.data == a.data && cb.ap == a.ap;
        check(r, "pack/parse round trip with camp and newestGuid " + e);

        std::string badCamp = blob;
        badCamp.back() ^= 0x01;
        Pkg cbBad;
        e.clear();
        check(!parse(badCamp, cbBad, e) && e == "campaign hash does not match",
              "parse refuses a corrupted camp byte (" + e + ")");

        std::string shortCamp = blob.substr(0, blob.size() - 3);
        Pkg cbShort;
        e.clear();
        check(!parse(shortCamp, cbShort, e), "parse refuses truncated camp payload (" + e + ")");

        std::string badNewest = pack(a);
        size_t nl = badNewest.find('\n');
        badNewest.insert(nl, " newest=too_short");
        Pkg cbNg;
        e.clear();
        check(parse(badNewest, cbNg, e) && cbNg.newestGuid.empty() && cbNg.camp.empty() && cbNg.data == a.data,
              "malformed newestGuid is ignored cleanly without failing parse " + e);

        std::string legacy = pack(a);
        Pkg cbLeg;
        e.clear();
        check(legacy.find(" camp=") == std::string::npos && legacy.find(" newest=") == std::string::npos &&
                  parse(legacy, cbLeg, e) && cbLeg.camp.empty() && cbLeg.newestGuid.empty() && cbLeg.data == a.data,
              "legacy S2SX1 without camp/newest parses identically " + e);

        // Counterfactual audit #4: signed overflow in apn + size + campn must return false cleanly, not throw
        {
            std::string ov = "S2SX1 id=91760000000099 guid=0123456789ABCDEF0123456789ABCDEF "
                             "size=9223372036854775807 hash=0000000000000000 kh=0 cid=- "
                             "ap=9223372036854775807 camp=12 camphash=0000000000000000\n0123456789";
            Pkg cbOv;
            e.clear();
            bool threw = false;
            bool ok = false;
            try
            {
                ok = parse(ov, cbOv, e);
            }
            catch (...)
            {
                threw = true;
            }
            check(!threw && !ok, "parse rejects LLONG_MAX ap+size+camp overflow cleanly without throwing (" + e + ")");
        }

        // Counterfactual audit #7: camp > 0 without camphash must be rejected
        {
            std::string noHash = pack(a);
            size_t nl2 = noHash.find('\n');
            noHash.insert(nl2, " camp=4");
            noHash += "CAMP";
            Pkg cbNoHash;
            e.clear();
            check(!parse(noHash, cbNoHash, e) && e == "missing campaign hash",
                  "parse rejects camp > 0 without camphash (" + e + ")");
        }
    }

    fs::path root = fs::temp_directory_path() / ("s2wpkg_" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(root);
    fs::create_directories(root / "br");
    fs::create_directories(root / "cl");
    std::wstring br = (root / "br").wstring(), cl = (root / "cl").wstring() + L"\\";
    fs::path savp = root / "0123456789ABCDEF0123456789ABCDEF.sav";
    wr(savp, sav);

    std::string g = "0123456789ABCDEF0123456789ABCDEF";
    {
        e.clear();
        bool r = freeze(br, savp.wstring(), g, 3, 2, "camp1", e);
        check(r, "freeze a real host save " + e);
    }
    check(rd(root / "br" / "wp_host.sav") == sav, "wp_host.sav is byte-identical to the host save");
    Frozen f;
    std::string fd;
    {
        e.clear();
        bool r = frozen(br, f, &fd, e) && f.guid == g && f.cid == "camp1" && f.kh == 2 && f.hs == 3 &&
                 f.size == (long long)sav.size() && fd == sav;
        check(r, "frozen reads the copy back " + e);
    }

    std::string bsav = sav;
    bsav[bsav.size() / 2] ^= 0x5a;
    fs::path badp = root / "bad.sav";
    wr(badp, bsav);
    {
        e.clear();
        bool r = !freeze(br, badp.wstring(), g, 4, 2, "camp1", e);
        check(r, "freeze refuses a save with a bad crc (" + e + ")");
    }
    {
        e.clear();
        bool r = frozen(br, f, &fd, e) && f.hs == 3 && fd == sav;
        check(r, "a refused freeze keeps the previous frozen copy");
    }
    {
        e.clear();
        bool r = !freeze(br, savp.wstring(), "short", 4, 2, "camp1", e);
        check(r, "freeze refuses a bad guid");
    }

    std::string log = "1.5\tQ1\n2.0\tQ2\n3.0\tQ3\n";
    std::string out;
    {
        e.clear();
        bool r = !pack_world(br, "1760000000000", log, "", out, f, e) && e == "not a world request";
        check(r, "pack_world refuses a join id");
    }
    {
        e.clear();
        bool r = !pack_world(br, "91760000000002", "1.5\tQ1\n", "", out, f, e);
        check(r, "pack_world refuses a quest log shorter than kh (" + e + ")");
    }
    {
        e.clear();
        const float hpos[3] = {111222.5f, 333444.0f, 555.5f};
        bool r = pack_world(br, "91760000000002", log, "p_ab12", out, f, e, hpos);
        check(r, "pack_world from the frozen copy with hostPos " + e);
    }
    Pkg w;
    {
        e.clear();
        bool r = parse(out, w, e) && w.id == "91760000000002" && w.hs == 3 && w.kh == 2 && w.own == "p_ab12" &&
                 w.guid == g && w.data == sav && w.hasHostPos && std::fabs(w.hostPos[0] - 111222.5f) < 0.2f &&
                 std::fabs(w.hostPos[1] - 333444.0f) < 0.2f && std::fabs(w.hostPos[2] - 555.5f) < 0.2f;
        check(r, "world package carries the frozen save, hs, own, and host_pos");
    }
    check(w.ap == "#S2CA 1 camp1\nW\tcamp1\n1\tQ1\n1\tQ2\n",
          "world package applied record holds the first kh quest events");

    Stored s;
    {
        e.clear();
        bool r = !store(cl, op, 2, s, e);
        check(r, "store refuses a join package (" + e + ")");
    }
    Pkg wb;
    parse(out, wb, e);
    wb.data = bsav;
    {
        e.clear();
        bool r = !store(cl, pack(wb), 2, s, e);
        check(r, "store refuses a world package whose save crc is bad (" + e + ")");
    }
    check(count_pkgs(root / "cl" / "wp_in") == 0, "nothing stored after refusals");

    std::string ids[3] = {"91760000000010", "91760000000020", "91760000000030"};
    for (int i = 0; i < 3; ++i)
    {
        std::string o2;
        Frozen f2;
        pack_world(br, ids[i], log, "", o2, f2, e);
        {
            e.clear();
            bool r = store(cl, o2, 2, s, e) && s.id == ids[i] && s.hs == 3 && s.kh == 2 && s.cid == "camp1" &&
                     s.size == (long long)sav.size();
            check(r, "store world package " + ids[i] + " " + e);
        }
    }
    check(count_pkgs(root / "cl" / "wp_in") == 2, "store keeps the newest 2 packages");
    check(!fs::exists(root / "cl" / "wp_in" / ("camp1__" + ids[0] + ".pkg")) &&
              fs::exists(root / "cl" / "wp_in" / ("camp1__" + ids[2] + ".pkg")),
          "store pruned the oldest");
    Pkg back;
    {
        e.clear();
        bool r = parse(rd(root / "cl" / "wp_in" / ("camp1__" + ids[2] + ".pkg")), back, e) && back.data == sav;
        check(r, "stored package holds the host save bytes");
    }
    Stored ls;
    check(last(cl, ls) && ls.id == ids[2] && ls.cid == "camp1" && ls.hs == 3 && ls.kh == 2 && ls.guid == g &&
              ls.file == "camp1__" + ids[2] + ".pkg",
          "last.txt names the newest package");

    std::string hs = rd(root / "br" / "wp_host.sav");
    hs[100] ^= 1;
    wr(root / "br" / "wp_host.sav", hs);
    {
        e.clear();
        bool r = !frozen(br, f, &fd, e) && !pack_world(br, "91760000000040", log, "", out, f, e);
        check(r, "a changed wp_host.sav is refused (" + e + ")");
    }

    // freeze() from <store>\Data\<guid>.sav bundles parent CampaignsSave.sav + newestGuid
    {
        fs::path br2 = root / "br_camp";
        fs::path store = root / "store";
        fs::create_directories(br2);
        fs::create_directories(store / "Data");
        std::string gOld = "11111111111111111111111111111111";
        std::string gNew = "22222222222222222222222222222222";
        std::string campBytes = std::string("CAMPAIGNS_SAV\x00\x01\x02PAYLOAD", 23);
        wr(store / "CampaignsSave.sav", campBytes);
        wr(store / "Data" / (gOld + ".sav"), sav);
        wr(store / "Data" / (gNew + ".sav"), sav);
        auto tOld = fs::file_time_type::clock::now() - std::chrono::minutes(10);
        auto tNew = fs::file_time_type::clock::now();
        fs::last_write_time(store / "Data" / (gOld + ".sav"), tOld);
        fs::last_write_time(store / "Data" / (gNew + ".sav"), tNew);

        std::wstring br2w = br2.wstring();
        e.clear();
        check(freeze(br2w, (store / "Data" / (gOld + ".sav")).wstring(), gOld, 5, 2, "camp2", e),
              "freeze in <store>\\Data\\ bundles CampaignsSave.sav " + e);
        Frozen fCamp;
        std::string fdCamp, campOut;
        e.clear();
        check(frozen(br2w, fCamp, &fdCamp, e, &campOut) && fCamp.guid == gOld && fCamp.newestGuid == gNew &&
                  fCamp.campSize == (long long)campBytes.size() && campOut == campBytes,
              "frozen reads back newestGuid and wp_host_camp.sav " + e);
        std::string pkgOut;
        e.clear();
        check(pack_world(br2w, "91760000000050", log, "p_1", pkgOut, fCamp, e),
              "pack_world succeeds with bundled CampaignsSave.sav " + e);
        Pkg wCamp;
        e.clear();
        check(parse(pkgOut, wCamp, e) && wCamp.guid == gOld && wCamp.newestGuid == gNew && wCamp.camp == campBytes &&
                  wCamp.data == sav,
              "packed world package carries camp bytes and newestGuid " + e);

        // Corrupt wp_host_camp.sav -> pack_world must still succeed with empty camp
        std::string corruptCamp = campBytes;
        corruptCamp[0] ^= 0xff;
        wr(br2 / "wp_host_camp.sav", corruptCamp);
        pkgOut.clear();
        e.clear();
        check(pack_world(br2w, "91760000000051", log, "p_1", pkgOut, fCamp, e) && parse(pkgOut, wCamp, e) &&
                  wCamp.camp.empty() && wCamp.newestGuid == gNew && wCamp.data == sav,
              "corrupt wp_host_camp.sav leaves camp empty without failing pack_world " + e);

        // Missing wp_host_camp.sav -> pack_world still succeeds with empty camp
        fs::remove(br2 / "wp_host_camp.sav");
        pkgOut.clear();
        e.clear();
        check(pack_world(br2w, "91760000000052", log, "p_1", pkgOut, fCamp, e) && parse(pkgOut, wCamp, e) &&
                  wCamp.camp.empty() && wCamp.data == sav,
              "missing wp_host_camp.sav leaves camp empty without failing pack_world " + e);

        // Counterfactual audit #8: non-hex 36-char .sav in Data\ is ignored by newest_guid_in()
        std::string badHexName = "NOT_A_VALID_HEX_GUID_32_CHARS_XX.sav";
        wr(store / "Data" / badHexName, sav);
        fs::last_write_time(store / "Data" / badHexName, fs::file_time_type::clock::now() + std::chrono::minutes(10));
        e.clear();
        check(freeze(br2w, (store / "Data" / (gOld + ".sav")).wstring(), gOld, 6, 2, "camp2", e),
              "freeze succeeds with non-hex 36-char .sav present " + e);
        Frozen fHex;
        e.clear();
        check(frozen(br2w, fHex, nullptr, e) && fHex.newestGuid == gNew,
              "newest_guid_in ignores non-hex 36-char .sav (" + fHex.newestGuid + ")");

        // Counterfactual audit #10: freeze without CampaignsSave.sav removes stale wp_host_camp.sav
        fs::remove(store / "CampaignsSave.sav");
        check(fs::exists(br2 / "wp_host_camp.sav"), "stale wp_host_camp.sav exists before re-freeze");
        e.clear();
        check(freeze(br2w, (store / "Data" / (gOld + ".sav")).wstring(), gOld, 7, 2, "camp2", e) &&
                  !fs::exists(br2 / "wp_host_camp.sav"),
              "freeze without CampaignsSave.sav removes stale wp_host_camp.sav");

        // SHA-256, local cache (wp_cache.sav / wp_cache.txt), cache-hit pack (0 B .sav payload), &
        // fulfill_cached
        check(sha256_hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
              "R6-#3a: sha256_hex empty vector matches FIPS 180-4");
        check(sha256_hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "R6-#3a: sha256_hex 'abc' matches FIPS 180-4");
        Frozen fSha;
        e.clear();
        check(frozen(br2w, fSha, nullptr, e) && fSha.sha256 == sha256_hex(sav) && fSha.hash == pkg_hash(sav),
              "R6-#3a: wp_host.txt stores sha256 and pkg_hash (" + e + ")");

        fs::path cliCacheBr = root / "cli_cache";
        fs::create_directories(cliCacheBr);
        std::wstring cliW = cliCacheBr.wstring();
        std::string fullOut;
        bool wasHit = true;
        e.clear();
        check(pack_world_or_hit(br2w, "91760000000060", log, "p_1", 0, -1, "", fullOut, fSha, wasHit, e) && !wasHit,
              "R6-#3a: pack_world_or_hit sends full payload on cache miss");
        Pkg fullPkg;
        e.clear();
        check(parse(fullOut, fullPkg, e) && !fullPkg.hit && fullPkg.data == sav && cache_save(cliW, fullPkg, e),
              "R6-#3a: client caches received world package to wp_cache.sav + wp_cache.txt " + e);
        check(cache_matches(cliW, fSha.hash, fSha.size, fSha.sha256),
              "R6-#3a: cache_matches confirms cached save matches host hash+size+sha256");

        std::string hitOut;
        wasHit = false;
        e.clear();
        check(pack_world_or_hit(br2w, "91760000000061", log, "p_1", fSha.hash, fSha.size, fSha.sha256, hitOut, fSha,
                                wasHit, e) &&
                  wasHit && hitOut.size() < 1024,
              "R6-#3a: matching hash produces tiny 0-byte-sav hit package (" + std::to_string(hitOut.size()) + " B)");
        Pkg hitPkg;
        e.clear();
        check(parse(hitOut, hitPkg, e) && hitPkg.hit && hitPkg.data.empty() && fulfill_cached(cliW, hitPkg, e) &&
                  !hitPkg.hit && hitPkg.data == sav,
              "R6-#3a: fulfill_cached reconstructs full save locally from wp_cache.sav " + e);

        // Corrupt wp_cache.sav -> fulfill_cached & cache_load must refuse cleanly
        std::string badCache = sav;
        badCache[10] ^= 0x55;
        wr(cliCacheBr / "wp_cache.sav", badCache);
        Pkg hitBad;
        e.clear();
        check(parse(hitOut, hitBad, e) && !fulfill_cached(cliW, hitBad, e),
              "R6-#3a: corrupted wp_cache.sav is rejected by fulfill_cached (" + e + ")");
    }

    fs::remove_all(root);
    std::printf("%s %d/%d\n", fails ? "FAIL" : "PASS", passes, passes + fails);
    return fails ? 1 : 0;
}
