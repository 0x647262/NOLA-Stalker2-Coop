#include <Windows.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#include "s2m_csave_logic.h"
#include "s2m_savefile.h"
#include "s2m_vault.h"
#include "s2m_vault_meta.h"
#include "s2m_wpkg.h"

extern "C" bool s2n_join_api_host(const std::wstring *br, int kh, double nowS, std::string *out);
extern "C" bool s2n_join_api_get(const std::wstring *br, std::string *state, std::string *id, double *money,
                                 std::string *items, std::string *qs, std::string *hand, std::string *w);
extern "C" bool s2n_join_api_mark(const std::wstring *br, const std::string *id, const std::string *st);
extern "C" bool s2n_join_api_want(const std::wstring *br, const std::string *id);
extern "C" bool s2n_join_api_in(const std::wstring *br, const std::string *id, std::string *state, std::string *detail);
extern "C" bool s2n_join_api_install(const std::wstring *br, const std::string *id, std::string *guid, int *kh,
                                     std::string *cid, std::string *err);
extern "C" bool s2n_join_api_undo(const std::wstring *br, const std::string *guid);
extern "C" bool s2n_join_api_wpfreeze_guid(const std::wstring *br, int hs, int kh, const std::string *wantGuid,
                                           std::string *guid, std::string *err);
extern "C" void s2n_join_api_test_dir(const std::wstring *d);
extern "C" void s2n_join_api_test_boot(long long ms);
extern "C" void s2n_save_api_set_folder(const std::wstring *f);
extern "C" bool s2n_save_api_folder(std::wstring *out);

namespace fs = std::filesystem;
static int fails = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++fails;
}
static void put(const fs::path &p, const std::string &d)
{
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(d.data(), (std::streamsize)d.size());
}
static std::string get(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

static uint64_t unix_ms_of(const fs::path &p)
{
    // Same conversion the vault uses: FILETIME (1601) to unix ms.
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count()) -
           11644473600000ULL;
}

static bool junction(const fs::path &link, const fs::path &target)
{
    const std::string cmd = "cmd /c mklink /J \"" + link.string() + "\" \"" + target.string() + "\" >nul 2>nul";
    return std::system(cmd.c_str()) == 0 && fs::exists(link);
}

static int count_tmp(const fs::path &dir)
{
    int n = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
        n += it->path().extension() == L".tmp" ? 1 : 0;
    return n;
}

static void put_vanilla(const fs::path &plat)
{
    put(plat / "SaveGames" / "CampaignsSave.sav", "VAN_IDX");
    put(plat / "SaveGames" / "AnalyticsData.sav", "VAN_ANA");
    put(plat / "SaveGames" / "Data" / "AAAA.sav", "VAN_SLOT_A");
    put(plat / "SaveGames" / "Data" / "BBBB.sav", "VAN_SLOT_B");
    put(plat / "SaveGames" / "Data" / "half.tmp", "TMP_DO_NOT_COPY");
    put(plat / "SaveGames" / "Thumbnails" / "AAAA.png", "VAN_THUMB");
    put(plat / "SaveGames" / "TempCampaigns" / "t.sav", "TEMP_DO_NOT_COPY");
    put(plat / "SaveGames" / "S2SE_Backups" / "b.sav", "BACKUP_DO_NOT_COPY");
}

static void seed_tests(const fs::path &root)
{
    using namespace csx;
    const fs::path base = root / "seed";
    auto hostOf = [](const fs::path &plat) { return plat / "SaveGamesNOLA" / "Host"; };
    auto run = [&](const fs::path &plat, const SeedLimits &lim = {}) {
        return seed_host_from_vanilla((plat / "SaveGames").wstring(), hostOf(plat).wstring() + L"\\", lim);
    };

    // Empty Host (Data\ pre-created, NolaMeta-only) seeds every platform that has source saves.
    {
        const fs::path steam = base / "a" / "STEAM", null = base / "a" / "NULL";
        for (const fs::path &plat : {steam, null})
        {
            put_vanilla(plat);
            fs::create_directories(hostOf(plat) / "Data");
            put(hostOf(plat) / "NolaMeta" / "nola_AAAA.sav", "META_KEEP");
        }
        const fs::path old = steam / "SaveGames" / "Data" / "AAAA.sav";
        fs::last_write_time(old, fs::last_write_time(old) - std::chrono::hours(48));
        const auto srcMt = fs::last_write_time(old);
        SeedResult r1 = run(steam), r2 = run(null);
        check(r1.why == SeedWhy::copied && !r1.partial && r1.marker && r1.failed == 0 && r1.files == 5,
              "seed: empty Host seeds slots, thumbnails, top-level files and the index");
        check(r2.why == SeedWhy::copied && r2.files == 5, "seed: second platform seeds independently");
        const fs::path h = hostOf(steam);
        check(get(h / "CampaignsSave.sav") == "VAN_IDX" && get(h / "Data" / "AAAA.sav") == "VAN_SLOT_A" &&
                  get(h / "Data" / "BBBB.sav") == "VAN_SLOT_B" && get(h / "Thumbnails" / "AAAA.png") == "VAN_THUMB" &&
                  get(h / "AnalyticsData.sav") == "VAN_ANA",
              "seed: copied bytes match the source");
        check(!fs::exists(h / "TempCampaigns") && !fs::exists(h / "S2SE_Backups") &&
                  !fs::exists(h / "Data" / "half.tmp"),
              "seed: editor backups, scratch folders and .tmp files stay behind");
        check(get(h / "NolaMeta" / "nola_AAAA.sav") == "META_KEEP", "seed: existing NolaMeta is untouched");
        check(get(steam / "SaveGames" / "CampaignsSave.sav") == "VAN_IDX" && fs::exists(old),
              "seed: normal saves are never modified");
        check(fs::last_write_time(h / "Data" / "AAAA.sav") == srcMt,
              "seed: slot write times are preserved (vault legacy rule and newest-save order keep working)");
        check(get(h / kSeedMarker).find("why=copied") != std::string::npos &&
                  get(h / kSeedMarker).find("partial=0") != std::string::npos,
              "seed: marker records the outcome");
        check(count_tmp(h) == 0, "seed: no temp file is left behind");

        // A later boot never re-seeds, even after the player removed the seeded index.
        fs::remove(h / "CampaignsSave.sav");
        SeedResult again = run(steam);
        check(again.why == SeedWhy::already_seeded && !fs::exists(h / "CampaignsSave.sav"),
              "seed: marker stops any later seeding");

        // Seeded slots obey the vault timeline rules: a legacy envelope (written without enqueue stamps) is valid
        // only while the slot file is not newer than the envelope plus the slack.
        namespace mt = s2m_vault::meta;
        mt::EnvHeader legacy;
        legacy.enq_seq = 0;
        mt::SavFileId sf;
        sf.present = true;
        sf.size = fs::file_size(h / "Data" / "AAAA.sav");
        sf.mtime_ms = unix_ms_of(h / "Data" / "AAAA.sav");
        check(mt::judge_meta(legacy, sf, sf.mtime_ms + 1000, [] { return std::optional<uint64_t>(); }) ==
                  mt::MetaVerdict::LegacyOk,
              "seed: legacy envelope written after the seeded slot is accepted");
        check(mt::judge_meta(legacy, sf, sf.mtime_ms - 6000, [] { return std::optional<uint64_t>(); }) ==
                  mt::MetaVerdict::Stale,
              "seed: legacy envelope older than the seeded slot by more than the slack is stale");
    }

    // Host that already holds saves is marked, not touched.
    {
        const fs::path plat = base / "b" / "STEAM";
        put_vanilla(plat);
        put(hostOf(plat) / "CampaignsSave.sav", "HOST_IDX");
        SeedResult r = run(plat);
        check(r.why == SeedWhy::host_has_saves && r.marker && r.files == 0,
              "seed: Host with a campaign index is marked and not copied into");
        check(get(hostOf(plat) / "CampaignsSave.sav") == "HOST_IDX" && !fs::exists(hostOf(plat) / "Data" / "AAAA.sav"),
              "seed: existing Host saves are not overwritten or mixed");

        const fs::path plat2 = base / "b2" / "STEAM";
        put_vanilla(plat2);
        put(hostOf(plat2) / "Data" / "CCCC.sav", "HOST_SLOT");
        check(run(plat2).why == SeedWhy::host_has_saves && !fs::exists(hostOf(plat2) / "CampaignsSave.sav"),
              "seed: Host with only a slot file also counts as non-empty");
    }

    // No campaign index in the source: nothing to seed, nothing recorded.
    {
        const fs::path plat = base / "c" / "STEAM";
        put(plat / "SaveGames" / "Data" / "AAAA.sav", "ORPHAN");
        SeedResult r = run(plat);
        check(r.why == SeedWhy::no_source && !r.marker && !fs::exists(hostOf(plat) / kSeedMarker),
              "seed: source without CampaignsSave.sav seeds nothing and leaves no marker");
        const fs::path plat2 = base / "c2" / "STEAM";
        check(run(plat2).why == SeedWhy::no_source, "seed: missing source folder is not an error");
    }

    // Caps are checked before any byte moves: the Host store stays clean and the marker never blocks anything.
    {
        const fs::path plat = base / "d" / "STEAM";
        put_vanilla(plat);
        SeedLimits few;
        few.max_files = 3;
        SeedResult r = run(plat, few);
        check(r.why == SeedWhy::over_cap && r.partial && r.marker && r.files == 0,
              "seed: file cap leaves the Host store untouched and records partial=1");
        check(!fs::exists(hostOf(plat) / "CampaignsSave.sav") && !fs::exists(hostOf(plat) / "Data" / "AAAA.sav") &&
                  get(hostOf(plat) / kSeedMarker).find("partial=1") != std::string::npos,
              "seed: file cap copied no half-seeded content");
        check(run(plat).why == SeedWhy::already_seeded, "seed: a capped seed is not retried");

        const fs::path plat2 = base / "d2" / "STEAM";
        put_vanilla(plat2);
        SeedLimits tiny;
        tiny.max_bytes = 10;
        check(run(plat2, tiny).why == SeedWhy::over_cap && !fs::exists(hostOf(plat2) / "Data" / "AAAA.sav"),
              "seed: byte cap behaves the same");
    }

    // Wall-clock budget: no index and no half files.
    {
        const fs::path plat = base / "e" / "STEAM";
        put_vanilla(plat);
        SeedLimits none;
        none.max_seconds = 0.0;
        SeedResult r = run(plat, none);
        check(r.why == SeedWhy::time_budget && r.partial && !fs::exists(hostOf(plat) / "CampaignsSave.sav") &&
                  count_tmp(hostOf(plat)) == 0,
              "seed: exhausted time budget stops cleanly without an index or temp files");
    }

    // A failed seed removes only what it copied: a thumbnail that was already in the Host store stays.
    {
        const fs::path plat = base / "e3" / "STEAM";
        put_vanilla(plat);
        put(hostOf(plat) / "Thumbnails" / "AAAA.png", "HOST_OWN_THUMB");
        const fs::path locked = plat / "SaveGames" / "Data" / "BBBB.sav";
        HANDLE hl =
            CreateFileW(locked.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        SeedResult r = run(plat);
        if (hl != INVALID_HANDLE_VALUE)
            CloseHandle(hl);
        check(hl != INVALID_HANDLE_VALUE && r.why == SeedWhy::copy_failed &&
                  get(hostOf(plat) / "Thumbnails" / "AAAA.png") == "HOST_OWN_THUMB" &&
                  !fs::exists(hostOf(plat) / "Data" / "AAAA.sav"),
              "seed: rollback keeps a file the Host store already had and removes the copied slot");
    }

    // A deadline already spent by an earlier platform: this store copies nothing and is left for the next boot.
    {
        const fs::path plat = base / "e2" / "STEAM";
        put_vanilla(plat);
        SeedLimits spent;
        spent.deadline = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        SeedResult r = run(plat, spent);
        check(r.why == SeedWhy::time_budget && r.files == 0 && !r.marker && !host_has_saves(hostOf(plat)),
              "seed: a spent shared deadline copies nothing and leaves no marker");
        check(run(plat).why == SeedWhy::copied, "seed: a store skipped by a spent deadline seeds on the next boot");
    }

    // A slot that cannot be read: the rest arrives, the index does not, nothing half-written remains.
    {
        const fs::path plat = base / "f" / "STEAM";
        put_vanilla(plat);
        const fs::path locked = plat / "SaveGames" / "Data" / "BBBB.sav";
        HANDLE hl =
            CreateFileW(locked.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        SeedResult r = run(plat);
        if (hl != INVALID_HANDLE_VALUE)
            CloseHandle(hl);
        check(hl != INVALID_HANDLE_VALUE && r.why == SeedWhy::copy_failed && r.failed == 1 && r.partial && !r.marker,
              "seed: unreadable slot ends the seed as partial and leaves no marker");
        check(!fs::exists(hostOf(plat) / "CampaignsSave.sav") && !fs::exists(hostOf(plat) / "Data" / "BBBB.sav") &&
                  !host_has_saves(hostOf(plat)) && count_tmp(hostOf(plat)) == 0,
              "seed: failed copy removes the slots it copied and leaves no index or temp file");
        SeedResult again = run(plat);
        check(again.why == SeedWhy::copied && fs::exists(hostOf(plat) / "CampaignsSave.sav") &&
                  fs::exists(hostOf(plat) / "Data" / "BBBB.sav"),
              "seed: once the slot is readable the next boot seeds in full");
    }

    // A junctioned SaveGames root still seeds; junctions found below it are skipped.
    {
        const fs::path plat = base / "g" / "STEAM";
        const fs::path real = base / "g_real";
        put(real / "CampaignsSave.sav", "JUN_IDX");
        put(real / "Data" / "AAAA.sav", "JUN_SLOT");
        put(base / "g_outside" / "outside.sav", "OUTSIDE");
        fs::create_directories(plat);
        const bool rootJ = junction(plat / "SaveGames", real);
        const bool nestedJ = junction(real / "Data" / "link", base / "g_outside");
        SeedResult r = run(plat);
        check(rootJ && nestedJ && r.why == SeedWhy::copied && r.reparse_root && r.skipped_reparse == 1,
              "seed: junctioned root seeds, nested junction is skipped and counted");
        check(get(hostOf(plat) / "Data" / "AAAA.sav") == "JUN_SLOT" && !fs::exists(hostOf(plat) / "Data" / "link") &&
                  !fs::exists(hostOf(plat) / "Data" / "outside.sav"),
              "seed: nothing is copied through a nested junction");
        // The junctions point into the scratch tree: drop them before the tree is removed.
        std::error_code rec;
        fs::remove(real / "Data" / "link", rec);
        fs::remove(plat / "SaveGames", rec);
    }
}

int main(int argc, char **argv)
{
    fs::path root = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "s2m_save_join_api";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::path H = root / "host", C = root / "client";
    std::wstring hs = (H / "saved").wstring() + L"\\", cs = (C / "saved").wstring() + L"\\";
    std::wstring hb = (H / "B").wstring() + L"\\", cb = (C / "B").wstring() + L"\\";
    std::string hostSave(2000, 'H'), cliSave(1500, 'C');
    const std::string G1 = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", G2 = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
    put(H / "saved/STEAM/SaveGames/CampaignsSave.sav", "idx");
    put(H / ("saved/STEAM/SaveGames/Data/" + G1 + ".sav"), hostSave);
    put(H / "B/quest_log.id", "cidX\n");
    put(H / "B/quest_log.txt", "1.5\tJ,a,b,c,s\n2.0\tN,s2\n3.0\tJ,a,b,c,s\n4.0\tJ,z\n");
    put(C / "saved/STEAM/SaveGames/CampaignsSave.sav", "idx");
    put(C / ("saved/STEAM/SaveGames/Data/" + G2 + ".sav"), cliSave);
    put(C / "B/sx_snap.txt",
        "#S2SX snap 1\nid\tSX1\nstate\ttaken\nmoney\t650\nhand\tGunX\t12\nI\tA012A\t3\nI\tGunX\t1\n");
    put(C / "B/s2u_questitems.txt", "QITEM1\n");

    std::string st, id, items, qs, hand, wc, d, guid, cid, err, out;
    double money = 0;
    int kh = -1;
    std::string sx = "SX1";
    check(s2n_join_api_want(&cb, &sx), "want SX1 writes sx_want.txt");
    check(get(C / "B/sx_want.txt") == "SX1\n", "sx_want.txt = SX1");
    check(s2n_join_api_in(&cb, &sx, &st, &d) && st == "none", "in before package = none");

    s2n_join_api_test_dir(&hs);
    put(H / "B/sx_req.txt", "SX1\n");
    check(s2n_join_api_host(&hb, -1, 10.0, &out) && out == "refused: host must save", "host refuses while kh=-1");
    check(s2n_join_api_host(&hb, 3, 10.5, &out) && out == "refused: host must save",
          "host rate limit 1 s keeps last state");
    check(s2n_join_api_host(&hb, 3, 12.0, &out) && out == "packaged SX1", "host packs with kh=3");
    std::string pkg = get(H / "B/sx_out.pkg");
    check(pkg.compare(0, 6, "S2SX1 ") == 0, "sx_out.pkg header");
    check(s2n_join_api_host(&hb, 3, 13.5, &out) && out == "served SX1", "same queue head is served once");
    put(H / "B/sx_req.txt", "SX2\n");
    check(s2n_join_api_host(&hb, 4, 15.0, &out) && out == "packaged SX2",
          "next queue head SX2 (late joiner while SX1 is in) gets its own package");
    std::string pkg2 = get(H / "B/sx_out.pkg");
    std::string h1 = pkg.substr(0, pkg.find('\n')), h2 = pkg2.substr(0, pkg2.find('\n'));
    std::printf("     SX1 header: %s\n     SX2 header: %s\n", h1.c_str(), h2.c_str());
    check(h2.find("id=SX2") != std::string::npos && h2.find("kh=4") != std::string::npos &&
              h1.find("id=SX1") != std::string::npos,
          "SX2 package carries its own id and the current kh");
    put(H / "B/sx_req.txt", "SX1\n");
    check(s2n_join_api_host(&hb, 3, 16.5, &out) && out == "packaged SX1", "head back to SX1 re-packs SX1");
    check(get(H / "B/sx_out.pkg") == pkg, "SX1 re-pack is byte-equal to the first SX1 package");

    put(C / "B/sx_in.pkg", pkg);
    s2n_join_api_test_dir(&cs);
    check(s2n_join_api_in(&cb, &sx, &st, &d) && st == "ready", "in after package = ready");
    std::printf("     detail: %s\n", d.c_str());
    std::string other = "SX9";
    check(!s2n_join_api_install(&cb, &other, &guid, &kh, &cid, &err), "install refuses another request id");
    check(s2n_join_api_install(&cb, &sx, &guid, &kh, &cid, &err), "install SX1");
    std::printf("     guid=%s kh=%d cid=%s err=%s\n", guid.c_str(), kh, cid.c_str(), err.c_str());
    check(guid == G2 && kh == 3 && cid == "cidX", "install returns client newest guid, kh, cid");
    check(get(C / ("saved/STEAM/SaveGames/Data/" + G2 + ".sav")) == hostSave,
          "client newest save now holds the host bytes");
    check(get(C / ("B/sx_backup_" + G2 + ".sav")) == cliSave, "backup of the client save");
    std::string ap = get(C / "B/client_applied.txt");
    std::printf("     client_applied: %s", ap.c_str());
    check(ap == "#S2CA 1 cidX\nW\tcidX\n2\tJ,a,b,c,s\n1\tN,s2\n",
          "client_applied = first kh=3 host steps, campaign stamped");
    check(get(C / ("B/n7ap_" + G2 + ".txt")) == ap, "n7ap copy");

    check(s2n_join_api_get(&cb, &st, &id, &money, &items, &qs, &hand, &wc) && st == "taken" && id == "SX1",
          "get taken SX1");
    std::printf("     items=%s qs=%s hand=%s money=%.0f\n", items.c_str(), qs.c_str(), hand.c_str(), money);
    check(items == "A012A=3,GunX=1" && qs == "QITEM1" && hand == "GunX" && money == 650, "get fields");
    std::string inst = "installed", bad = "bogus";
    check(!s2n_join_api_mark(&cb, &sx, &bad), "mark refuses unknown state");
    check(!s2n_join_api_mark(&cb, &other, &inst), "mark refuses other id");
    check(s2n_join_api_mark(&cb, &sx, &inst), "mark installed");
    check(s2n_join_api_get(&cb, &st, &id, &money, &items, &qs, &hand, &wc) && st == "installed", "get installed");
    std::string empty;
    check(s2n_join_api_want(&cb, &empty) && !fs::exists(C / "B/sx_want.txt"), "want '' removes sx_want.txt");
    check(s2n_join_api_undo(&cb, &guid), "undo");
    check(get(C / ("saved/STEAM/SaveGames/Data/" + G2 + ".sav")) == cliSave, "undo restores the client save");
    std::string badg = "XYZ";
    check(!s2n_join_api_undo(&cb, &badg), "undo refuses a bad guid");

    std::wstring fo, nola = L"SaveGamesNOLA", norm = L"SaveGames";
    check(s2n_save_api_folder(&fo) && fo == L"SaveGames", "store folder default SaveGames");
    s2n_save_api_set_folder(&nola);
    check(s2n_save_api_folder(&fo) && fo == nola, "store folder set to SaveGamesNOLA");
    const std::string G3 = "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC", G4 = "DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD";
    std::string hostCoop(1800, 'h'), cliCoop(1700, 'c');
    put(H / "saved/STEAM/SaveGamesNOLA/CampaignsSave.sav", "idx");
    put(H / ("saved/STEAM/SaveGamesNOLA/Data/" + G3 + ".sav"), hostCoop);
    put(C / "saved/STEAM/SaveGamesNOLA/CampaignsSave.sav", "idx");
    put(C / ("saved/STEAM/SaveGamesNOLA/Data/" + G4 + ".sav"), cliCoop);
    std::string sx3 = "SX3";
    check(s2n_join_api_want(&cb, &sx3), "coop store: want SX3");
    s2n_join_api_test_dir(&hs);
    put(H / "B/sx_req.txt", "SX3\n");
    check(s2n_join_api_host(&hb, 3, 30.0, &out) && out == "packaged SX3", "coop store: host packs SX3");
    std::string pkg3 = get(H / "B/sx_out.pkg");
    check(pkg3.find(hostCoop) != std::string::npos && pkg3.find(hostSave) == std::string::npos,
          "coop store: package holds the host co-op save, not the normal one");
    put(C / "B/sx_in.pkg", pkg3);
    s2n_join_api_test_dir(&cs);
    std::string g3;
    check(s2n_join_api_install(&cb, &sx3, &g3, &kh, &cid, &err) && g3 == G4,
          "coop store: install targets the client co-op save");
    check(get(C / ("saved/STEAM/SaveGamesNOLA/Data/" + G4 + ".sav")) == hostCoop,
          "coop store: client co-op save holds the host bytes");
    check(get(C / ("saved/STEAM/SaveGames/Data/" + G2 + ".sav")) == cliSave &&
              get(H / ("saved/STEAM/SaveGames/Data/" + G1 + ".sav")) == hostSave,
          "coop store: normal saves untouched");
    check(s2n_join_api_undo(&cb, &g3) && get(C / ("saved/STEAM/SaveGamesNOLA/Data/" + G4 + ".sav")) == cliCoop,
          "coop store: undo restores the client co-op save");
    s2n_save_api_set_folder(&norm);
    s2n_join_api_test_dir(&hs);
    put(H / "B/sx_req.txt", "91760000000001\n");
    check(s2n_join_api_host(&hb, -1, 40.0, &out) && out == "refused: host must save",
          "world request while the host loaded and did not save (kh=-1): refused, not served from the frozen save");
    check(s2n_join_api_host(&hb, 3, 41.5, &out) && out.rfind("world refused: ", 0) == 0,
          "world request with kh=3 and nothing frozen: goes to the frozen save check");

    std::wstring ob = (H / "B_old").wstring() + L"\\";
    put(H / "B_old/sx_req.txt", "1792414609757\n");
    s2n_join_api_test_boot(100000000000000LL);
    check(s2n_join_api_host(&ob, 3, 50.0, &out) && out == "idle",
          "request file older than this game run: removed at the first read, not acted on");
    check(!fs::exists(H / "B_old/sx_req.txt"), "stale sx_req.txt deleted");
    put(H / "B_old/sx_req.txt", "SX7\n");
    check(s2n_join_api_host(&ob, 3, 51.5, &out) && out.rfind("refused:", 0) != 0 && out != "idle" &&
              fs::exists(H / "B_old/sx_req.txt"),
          "a request written after the first read is live (checked once per bridge)");
    std::printf("     live request after the boot check: %s\n", out.c_str());
    s2n_join_api_test_boot(0);
    std::wstring nb = (H / "B_new").wstring() + L"\\";
    put(H / "B_new/sx_req.txt", "SX8\n");
    check(s2n_join_api_host(&nb, 3, 53.0, &out) && fs::exists(H / "B_new/sx_req.txt") && out != "idle",
          "request newer than the game start: kept and handled");

    // -------------------------------------------------------------------------
    // P3: 3-Store Co-op Saves path mapping, traversal checks, and legacy migration
    // -------------------------------------------------------------------------
    {
        using namespace csx;
        check(std::string(store_name(Store::normal)) == "normal" &&
                  std::string(store_name(Store::coop_host)) == "coop_host" &&
                  std::string(store_name(Store::coop_client)) == "coop_client",
              "3store: store_name maps normal / coop_host / coop_client");
        std::wstring sp;
        check(store_path(L"SaveGames\\", L"SaveGamesNOLA", Store::normal, sp) && sp == L"SaveGames\\",
              "3store: normal -> SaveGames\\");
        check(store_path(L"SaveGames\\", L"SaveGamesNOLA", Store::coop_host, sp) && sp == L"SaveGamesNOLA\\Host\\",
              "3store: coop_host -> SaveGamesNOLA\\Host\\");
        check(store_path(L"SaveGames\\", L"SaveGamesNOLA", Store::coop_client, sp) && sp == L"SaveGamesNOLA\\Client\\",
              "3store: coop_client -> SaveGamesNOLA\\Client\\");
        check(store_path(L"SaveGames/", L"SaveGamesNOLA", Store::coop_host, sp) && sp == L"SaveGamesNOLA/Host/",
              "3store: preserves forward slash separator from normal");
        check(store_path(L"SaveGames", L"SaveGamesNOLA", Store::coop_client, sp) && sp == L"SaveGamesNOLA\\Client\\",
              "3store: defaults to backslash when normal has no trailing sep");

        check(coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\Host", sp) && sp == L"SaveGamesNOLA\\Host\\",
              "3store: coop_subpath accepts single subfolder");
        check(coop_subpath(L"SaveGames\\", L"SaveGamesNOLA/Client", sp) && sp == L"SaveGamesNOLA\\Client\\",
              "3store: coop_subpath normalizes forward slash to normal sep");
        check(!coop_subpath(L"SaveGames\\", L"..\\Host", sp) && sp.empty(),
              "3store: rejects parent traversal in first segment");
        check(!coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\..", sp),
              "3store: rejects parent traversal in second segment");
        check(!coop_subpath(L"SaveGames\\", L".\\Host", sp) && !coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\.", sp),
              "3store: rejects dot segments");
        check(!coop_subpath(L"SaveGames\\", L"\\SaveGamesNOLA\\Host", sp) &&
                  !coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\Host\\", sp) &&
                  !coop_subpath(L"SaveGames\\", L"/SaveGamesNOLA/Host", sp),
              "3store: rejects leading/trailing separators");
        check(!coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\\\Host", sp) &&
                  !coop_subpath(L"SaveGames\\", L"SaveGamesNOLA//Host", sp) &&
                  !coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\/Host", sp),
              "3store: rejects double separators");
        check(!coop_subpath(L"SaveGames\\", L"SaveGamesNOLA\\Host\\Extra", sp),
              "3store: rejects more than one subfolder level");
        check(!coop_subpath(L"SaveGames\\", L"C:SaveGamesNOLA\\Host", sp) &&
                  !coop_subpath(L"SaveGames\\", L"C:\\Host", sp),
              "3store: rejects drive letters");
        check(!coop_subpath(L"SaveGames\\", L"SaveGames\\Host", sp),
              "3store: rejects subfolder under normal SaveGames");

        check(detect_store(L"SaveGames\\", L"SaveGamesNOLA") == Store::normal, "3store: detect normal");
        check(detect_store(L"SaveGamesNOLA\\Host\\", L"SaveGamesNOLA") == Store::coop_host &&
                  detect_store(L"savegamesnola/host/", L"SaveGamesNOLA") == Store::coop_host,
              "3store: detect coop_host case/sep-insensitive");
        check(detect_store(L"SaveGamesNOLA\\Client\\", L"SaveGamesNOLA") == Store::coop_client &&
                  detect_store(L"savegamesnola/client/", L"SaveGamesNOLA") == Store::coop_client,
              "3store: detect coop_client case/sep-insensitive");
        check(is_legacy_flat(L"SaveGamesNOLA\\", L"SaveGamesNOLA") &&
                  !is_legacy_flat(L"SaveGamesNOLA\\Host\\", L"SaveGamesNOLA"),
              "3store: detect legacy flat SaveGamesNOLA");

        fs::path platDir = root / "p3_plat" / "STEAM";
        check(ensure_store_dirs(platDir.wstring(), L"SaveGamesNOLA\\Host") &&
                  fs::is_directory(platDir / "SaveGamesNOLA" / "Host" / "Data"),
              "3store: ensure_store_dirs creates Host\\Data");
        check(ensure_store_dirs(platDir.wstring(), L"SaveGamesNOLA\\Client") &&
                  fs::is_directory(platDir / "SaveGamesNOLA" / "Client" / "Data"),
              "3store: ensure_store_dirs creates Client\\Data");

        // Legacy flat SaveGamesNOLA -> SaveGamesNOLA\Host non-destructive migration
        fs::path legRoot = root / "p3_mig" / "STEAM" / "SaveGamesNOLA";
        put(legRoot / "CampaignsSave.sav", "LEG_IDX_BYTES");
        put(legRoot / "Data" / (G1 + ".sav"), "LEG_SAVE_1");
        put(legRoot / "extra.sav", "LEG_EXTRA");
        put(legRoot / "Client" / "CampaignsSave.sav", "CLIENT_DO_NOT_COPY");
        put(legRoot / "NolaMeta" / "taken.sav", "META_DO_NOT_COPY");

        MigrateResult m1 = migrate_legacy_flat_to_host(legRoot.wstring());
        check(m1.needed && m1.ok && m1.files == 3 && m1.failed == 0,
              "3store: legacy migration copies flat files + Data\\ into Host\\");
        check(get(legRoot / "Host" / "CampaignsSave.sav") == "LEG_IDX_BYTES" &&
                  get(legRoot / "Host" / "Data" / (G1 + ".sav")) == "LEG_SAVE_1" &&
                  get(legRoot / "Host" / "extra.sav") == "LEG_EXTRA",
              "3store: migrated Host\\ files match originals byte-for-byte");
        check(!fs::exists(legRoot / "Host" / "Client") && !fs::exists(legRoot / "Host" / "NolaMeta"),
              "3store: legacy migration excludes Client\\ and NolaMeta\\ subdirs");
        check(get(legRoot / "CampaignsSave.sav") == "LEG_IDX_BYTES" &&
                  get(legRoot / "Data" / (G1 + ".sav")) == "LEG_SAVE_1",
              "3store: legacy migration is non-destructive (originals preserved)");
        MigrateResult m2 = migrate_legacy_flat_to_host(legRoot.wstring());
        check(!m2.needed && m2.ok && m2.files == 0,
              "3store: legacy migration is idempotent once Host\\CampaignsSave.sav exists");
        seed_tests(root);

        // Verify s2n_save_api works with subfolder store paths (SaveGamesNOLA\Host vs SaveGamesNOLA\Client)
        std::wstring hostRel = L"SaveGamesNOLA\\Host";
        std::wstring clientRel = L"SaveGamesNOLA\\Client";
        put(H / "saved/STEAM/SaveGamesNOLA/Host/CampaignsSave.sav", "idx_h");
        put(H / ("saved/STEAM/SaveGamesNOLA/Host/Data/" + G3 + ".sav"), hostCoop);
        put(C / "saved/STEAM/SaveGamesNOLA/Client/CampaignsSave.sav", "idx_c");
        put(C / ("saved/STEAM/SaveGamesNOLA/Client/Data/" + G4 + ".sav"), cliCoop);
        s2n_save_api_set_folder(&hostRel);
        check(s2n_save_api_folder(&fo) && fo == hostRel, "3store: s2n_save_api_folder stores SaveGamesNOLA\\Host");
        std::string sx4 = "SX4";
        put(H / "B/sx_req.txt", "SX4\n");
        s2n_join_api_test_dir(&hs);
        check(s2n_join_api_host(&hb, 3, 60.0, &out) && out == "packaged SX4",
              "3store: host packages from SaveGamesNOLA\\Host");
        std::string pkg4 = get(H / "B/sx_out.pkg");
        put(C / "B/sx_in.pkg", pkg4);
        s2n_save_api_set_folder(&clientRel);
        s2n_join_api_test_dir(&cs);
        std::string g4;
        check(s2n_join_api_install(&cb, &sx4, &g4, &kh, &cid, &err) && g4 == G4 &&
                  get(C / ("saved/STEAM/SaveGamesNOLA/Client/Data/" + G4 + ".sav")) == hostCoop,
              "3store: client installs into SaveGamesNOLA\\Client without touching Host or SaveGames");
        s2n_save_api_set_folder(&norm);
    }

    // -------------------------------------------------------------------------
    // P3: Steam-Cloud NolaMeta\*.sav vault & taken mirror + restore
    // -------------------------------------------------------------------------
    {
        using namespace s2m_vault::cloud;
        std::wstring sav, loc;
        check(local_to_mirror_name(L"taken.txt", sav) && sav == L"taken.sav", "cloud: taken.txt -> taken.sav");
        check(local_to_mirror_name(L"art_taken.txt", sav) && sav == L"art_taken.sav",
              "cloud: art_taken.txt -> art_taken.sav");
        check(local_to_mirror_name(L"vault\\shared_stash.txt", sav) && sav == L"vault_shared_stash.sav",
              "cloud: vault\\shared_stash.txt -> vault_shared_stash.sav");
        check(local_to_mirror_name(L"vault/latest_abc123.txt", sav) && sav == L"vault_latest_abc123.sav",
              "cloud: vault/latest_abc123.txt -> vault_latest_abc123.sav");
        check(!local_to_mirror_name(L"vault\\..\\evil.txt", sav) && !local_to_mirror_name(L"other.txt", sav),
              "cloud: rejects unsafe or non-mirrored local paths");
        check(mirror_name_to_local(L"taken.sav", loc) && loc == L"taken.txt" &&
                  mirror_name_to_local(L"art_taken.sav", loc) && loc == L"art_taken.txt" &&
                  mirror_name_to_local(L"vault_latest_abc123.sav", loc) && loc == L"vault\\latest_abc123.txt",
              "cloud: reverse mapping NolaMeta\\*.sav -> Saved\\NOLA\\*");
        check(!mirror_name_to_local(L"CampaignsSave.sav", loc) && !mirror_name_to_local(L"vault_..sav", loc) &&
                  !mirror_name_to_local(L"vault_bad.name.sav", loc),
              "cloud: ignores non-NOLA or malformed .sav filenames");

        fs::path bridgeA = root / "p3_cloud" / "bridgeA";
        fs::path bridgeB = root / "p3_cloud" / "bridgeB";
        fs::path metaDir = root / "p3_cloud" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        put(bridgeA / "taken.txt", "item@1,2,3;BP_Box;Bandage\n");
        put(bridgeA / "art_taken.txt", "2\t12345\t1\t1\n");
        put(bridgeA / "vault" / "shared_stash.txt", "S1;1|Bandage");
        put(bridgeA / "vault" / "latest_c0ffee.txt", "V1|500|100;I|2|Medkit");

        check(mirror_file(bridgeA, metaDir, L"taken.txt") && fs::is_regular_file(metaDir / "taken.sav") &&
                  !fs::exists(metaDir / "taken.sav.tmp"),
              "cloud: mirror_file writes taken.sav atomically");
        check(mirror_file(bridgeA, metaDir, L"art_taken.txt") && fs::is_regular_file(metaDir / "art_taken.sav"),
              "cloud: mirror_file writes art_taken.sav");
        check(mirror_bytes(metaDir, L"vault\\shared_stash.txt", "S1;1|Bandage") &&
                  mirror_bytes(metaDir, L"vault\\latest_c0ffee.txt", "V1|500|100;I|2|Medkit"),
              "cloud: mirror_bytes writes vault_*.sav");
        put(metaDir / "CampaignsSave.sav", "IGNORED");

        // Restore when missing (fresh PC / bridgeB)
        RestoreReport r1 = restore_from_mirror(bridgeB, metaDir);
        check(r1.restored == 4 && r1.skipped == 0 && r1.failed == 0,
              "cloud: restore_from_mirror restores all 4 missing files into Saved\\NOLA");
        check(get(bridgeB / "taken.txt") == "item@1,2,3;BP_Box;Bandage\n" &&
                  get(bridgeB / "art_taken.txt") == "2\t12345\t1\t1\n" &&
                  get(bridgeB / "vault" / "shared_stash.txt") == "S1;1|Bandage" &&
                  get(bridgeB / "vault" / "latest_c0ffee.txt") == "V1|500|100;I|2|Medkit",
              "cloud: restored contents match byte-for-byte");

        // Equal mtime -> skipped
        RestoreReport r2 = restore_from_mirror(bridgeB, metaDir);
        check(r2.restored == 0 && r2.skipped == 4 && r2.failed == 0,
              "cloud: equal mtime files are skipped on repeat restore");

        // Mirror strictly newer -> restored
        auto baseTime = fs::last_write_time(metaDir / "taken.sav");
        put(metaDir / "taken.sav", "item@1,2,3;BP_Box;Bandage\nitem@4,5,6;BP_Box;Medkit\n");
        fs::last_write_time(metaDir / "taken.sav", baseTime + std::chrono::seconds(30));
        RestoreReport r3 = restore_from_mirror(bridgeB, metaDir);
        check(r3.restored == 1 && r3.skipped == 3 && r3.failed == 0 &&
                  get(bridgeB / "taken.txt") == "item@1,2,3;BP_Box;Bandage\nitem@4,5,6;BP_Box;Medkit\n",
              "cloud: restore_from_mirror overwrites local when NolaMeta is strictly newer");

        // Local strictly newer -> skipped (mirror is older)
        put(bridgeB / "art_taken.txt", "2\t99999\t2\t1\n");
        fs::last_write_time(bridgeB / "art_taken.txt", baseTime + std::chrono::seconds(60));
        RestoreReport r4 = restore_from_mirror(bridgeB, metaDir);
        check(r4.restored == 0 && r4.skipped == 4 && r4.failed == 0 &&
                  get(bridgeB / "art_taken.txt") == "2\t99999\t2\t1\n",
              "cloud: restore_from_mirror skips when local file is newer than NolaMeta");

        // A2 #7: prune_mirror_vault & synced enqueue_prune remove old vault_*.sav while keeping protected files
        fs::path pruneMeta = root / "p3_cloud" / "prune_meta";
        fs::path pruneBridge = root / "p3_cloud" / "prune_bridge";
        auto t0 = fs::file_time_type::clock::now() - std::chrono::hours(2);
        for (int i = 0; i < 5; ++i)
        {
            fs::path p = pruneMeta / ("vault_guid" + std::to_string(i) + "_c0ffee.sav");
            put(p, "V1|guid" + std::to_string(i));
            fs::last_write_time(p, t0 + std::chrono::seconds(i * 10));
        }
        put(pruneMeta / "vault_latest_c0ffee.sav", "V1|latest");
        put(pruneMeta / "vault_shared_stash.sav", "S1;1|Bandage");
        put(pruneMeta / "taken.sav", "taken");
        put(pruneMeta / "art_taken.sav", "art");
        put(pruneMeta / "CampaignsSave.sav", "game");
        size_t pruned = prune_mirror_vault(pruneMeta, 2);
        check(pruned == 3 && !fs::exists(pruneMeta / "vault_guid0_c0ffee.sav") &&
                  !fs::exists(pruneMeta / "vault_guid1_c0ffee.sav") &&
                  !fs::exists(pruneMeta / "vault_guid2_c0ffee.sav") &&
                  fs::exists(pruneMeta / "vault_guid3_c0ffee.sav") && fs::exists(pruneMeta / "vault_guid4_c0ffee.sav"),
              "A2-#7a: prune_mirror_vault deletes oldest vault_*.sav beyond maxKeep");
        check(fs::exists(pruneMeta / "vault_latest_c0ffee.sav") && fs::exists(pruneMeta / "vault_shared_stash.sav") &&
                  fs::exists(pruneMeta / "taken.sav") && fs::exists(pruneMeta / "art_taken.sav") &&
                  fs::exists(pruneMeta / "CampaignsSave.sav"),
              "A2-#7b: prune_mirror_vault preserves vault_latest_*, vault_shared_stash, and non-vault files");

        MirrorQueue pq;
        check(pq.enqueue_prune({L"vault\\guid3_c0ffee.txt"}), "A2-#7c: enqueue_prune accepts deleted local vault rel");
        pq.drain(pruneBridge, pruneMeta, 60);
        check(!fs::exists(pruneMeta / "vault_guid3_c0ffee.sav") && fs::exists(pruneMeta / "vault_guid4_c0ffee.sav"),
              "A2-#7d: drained enqueue_prune removes matching NolaMeta\\vault_<name>.sav");

        // A2 #12: mtime is captured at enqueue time so later local overwrites never stamp old bytes with newer mtime
        fs::path mtBridge = root / "p3_cloud" / "mt_bridge";
        fs::path mtMeta = root / "p3_cloud" / "mt_meta";
        fs::path mtLocal = mtBridge / "vault" / "latest_mt.txt";
        put(mtLocal, "V1|old_bytes");
        fs::last_write_time(mtLocal, t0);
        auto oldMt = fs::last_write_time(mtLocal);
        MirrorQueue mq;
        check(mq.enqueue(mtBridge, L"vault\\latest_mt.txt", std::string("V1|old_bytes")),
              "A2-#12a: MirrorQueue::enqueue captures enqueue-time mtime");
        put(mtLocal, "V1|newer_bytes");
        fs::last_write_time(mtLocal, t0 + std::chrono::seconds(120));
        mq.drain(mtBridge, mtMeta, 60);
        auto stampedMt = fs::last_write_time(mtMeta / "vault_latest_mt.sav");
        check(get(mtMeta / "vault_latest_mt.sav") == "V1|old_bytes" && stampedMt == oldMt,
              "A2-#12b: drained old bytes retain enqueue-time mtime instead of newer local file mtime");

        // A2 #8: shutdown drains pending writes via WaitForThreadpoolWorkCallbacks(w, FALSE) and sync fallback
        fs::path sdBridge = root / "p3_cloud" / "sd_bridge";
        fs::path sdMeta = root / "p3_cloud" / "sd_meta";
        struct ShutdownCtx
        {
            MirrorQueue q;
            fs::path bdir;
            fs::path mdir;
        } ctx{{}, sdBridge, sdMeta};
        auto workCb = [](PTP_CALLBACK_INSTANCE, PVOID p, PTP_WORK) {
            auto *c = static_cast<ShutdownCtx *>(p);
            c->q.drain(c->bdir, c->mdir, 60);
        };
        PTP_WORK w = CreateThreadpoolWork(workCb, &ctx, nullptr);
        check(w != nullptr, "A2-#8a: CreateThreadpoolWork succeeds for shutdown flush test");
        put(sdBridge / "vault" / "latest_sd1.txt", "V1|sd1");
        put(sdBridge / "vault" / "latest_sd2.txt", "V1|sd2");
        {
            std::unique_lock<std::mutex> holdIo(ctx.q.ioMu);
            ctx.q.enqueue(sdBridge, L"vault\\latest_sd1.txt", std::string("V1|sd1"));
            ctx.q.enqueue(sdBridge, L"vault\\latest_sd2.txt", std::string("V1|sd2"));
            SubmitThreadpoolWork(w);
            {
                std::lock_guard<std::mutex> lk(ctx.q.mu);
                ctx.q.accepting.store(false, std::memory_order_release);
            }
            check(!ctx.q.enqueue(sdBridge, L"vault\\latest_sd3.txt", std::string("V1|sd3")),
                  "A2-#8b: enqueues after accepting=false are rejected");
        }
        WaitForThreadpoolWorkCallbacks(w, FALSE);
        CloseThreadpoolWork(w);
        check(get(sdMeta / "vault_latest_sd1.sav") == "V1|sd1" && get(sdMeta / "vault_latest_sd2.sav") == "V1|sd2" &&
                  !fs::exists(sdMeta / "vault_latest_sd3.sav"),
              "A2-#8c: shutdown drains all pre-shutdown pending writes to disk without dropping them");

        // Synchronous fallback when PTP_WORK is null
        MirrorQueue fb;
        put(sdBridge / "vault" / "latest_fb.txt", "V1|fallback");
        fb.enqueue(sdBridge, L"vault\\latest_fb.txt", std::string("V1|fallback"));
        fb.accepting.store(false, std::memory_order_release);
        fb.drain(sdBridge, sdMeta, 60);
        check(get(sdMeta / "vault_latest_fb.sav") == "V1|fallback",
              "A2-#8d: synchronous drain flushes pending writes when accepting=false and work is null");
    }

    // -------------------------------------------------------------------------
    // wp_freeze_do bundles CampaignsSave.sav + newestGuid into wp_host
    // -------------------------------------------------------------------------
    {
        fs::path r5H = root / "r5_host";
        std::wstring r5s = (r5H / "saved").wstring() + L"\\";
        std::wstring r5b = (r5H / "B").wstring() + L"\\";
        auto makeValidSav = [](char fill) {
            std::string s(2048, fill);
            uint32_t c = s2m_savefile::crc32(s.data(), s.size() - 4);
            std::memcpy(s.data() + s.size() - 4, &c, 4);
            return s;
        };
        const std::string gOld = "11111111111111111111111111111111";
        const std::string gNew = "22222222222222222222222222222222";
        const std::string savOld = makeValidSav('O');
        const std::string savNew = makeValidSav('N');
        const std::string campBytes = std::string("R5_CAMP\x00\x01\x02\xfeIDX", 14);
        put(r5H / "saved/STEAM/SaveGames/CampaignsSave.sav", campBytes);
        put(r5H / ("saved/STEAM/SaveGames/Data/" + gOld + ".sav"), savOld);
        put(r5H / ("saved/STEAM/SaveGames/Data/" + gNew + ".sav"), savNew);
        auto tOld = fs::file_time_type::clock::now() - std::chrono::minutes(10);
        auto tNew = fs::file_time_type::clock::now();
        fs::last_write_time(r5H / ("saved/STEAM/SaveGames/Data/" + gOld + ".sav"), tOld);
        fs::last_write_time(r5H / ("saved/STEAM/SaveGames/Data/" + gNew + ".sav"), tNew);
        put(r5H / "B/quest_log.id", "r5cid\n");
        put(r5H / "B/quest_log.txt", "1.0\tJ,a\n2.0\tJ,b\n");

        s2n_save_api_set_folder(&norm);
        s2n_join_api_test_dir(&r5s);
        std::string gotGuid, ferr;
        check(s2n_join_api_wpfreeze_guid(&r5b, 4, 2, &gOld, &gotGuid, &ferr) && gotGuid == gOld,
              "R5: wp_freeze_do freezes requested older guid with CampaignsSave.sav");
        check(get(r5H / "B/wp_host_camp.sav") == campBytes, "R5: wp_host_camp.sav holds host CampaignsSave.sav");

        put(r5H / "B/sx_req.txt", "91760000000101\n");
        std::string hOut;
        check(s2n_join_api_host(&r5b, 2, 100.0, &hOut) && hOut == "packed world 91760000000101",
              "R5: host_do packs world package with camp + newestGuid");
        s2m_wpkg::Pkg wPkg;
        std::string pErr;
        check(s2m_wpkg::parse(get(r5H / "B/sx_out.pkg"), wPkg, pErr) && wPkg.guid == gOld && wPkg.newestGuid == gNew &&
                  wPkg.camp == campBytes && wPkg.data == savOld,
              "R5: parsed world package carries camp, newestGuid, and frozen save");

        // Counterfactual audit #8 & #10: non-hex 36-char .sav ignored by newest_guid(), and stale wp_host_camp.sav
        // deleted
        put(r5H / "saved/STEAM/SaveGames/Data/ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ.sav", savNew);
        fs::last_write_time(r5H / "saved/STEAM/SaveGames/Data/ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ.sav",
                            fs::file_time_type::clock::now() + std::chrono::minutes(10));
        std::string emptyWant;
        gotGuid.clear();
        ferr.clear();
        check(s2n_join_api_wpfreeze_guid(&r5b, 5, 2, &emptyWant, &gotGuid, &ferr) && gotGuid == gNew,
              "R5-audit8: newest_guid ignores non-hex 36-char .sav");

        // Remove CampaignsSave.sav -> freeze cannot find CampaignsSave.sav (data_dir needs CampaignsSave.sav in NULL or
        // STEAM; test stale wp_host_camp.sav removal when CampaignsSave.sav is empty (0 bytes) so data_dir still
        // resolves)
        put(r5H / "saved/STEAM/SaveGames/CampaignsSave.sav", "");
        check(fs::exists(r5H / "B/wp_host_camp.sav"), "R5-audit10: stale wp_host_camp.sav present before re-freeze");
        gotGuid.clear();
        ferr.clear();
        check(s2n_join_api_wpfreeze_guid(&r5b, 6, 2, &gOld, &gotGuid, &ferr) && !fs::exists(r5H / "B/wp_host_camp.sav"),
              "R5-audit10: wp_freeze_do deletes stale wp_host_camp.sav when CampaignsSave.sav not written");

        // sx_req.txt with matching hash/size triggers 0-byte-sav cache-hit package
        s2m_wpkg::Frozen fHit;
        std::string fErr;
        check(s2m_wpkg::frozen(r5b, fHit, nullptr, fErr) && !fHit.sha256.empty(),
              "R6-#3a: wp_freeze_do writes sha256 into wp_host.txt");
        put(r5H / "B/sx_req.txt", "91760000000102 hash=" + s2m_wpkg::hex16(fHit.hash) +
                                      " size=" + std::to_string(fHit.size) + " sha256=" + fHit.sha256 + "\n");
        hOut.clear();
        check(s2n_join_api_host(&r5b, 2, 102.0, &hOut) && hOut == "packed world 91760000000102",
              "R6-#3a: host_do handles sx_req.txt with hash/size/sha256");
        std::string hitBlob = get(r5H / "B/sx_out.pkg");
        s2m_wpkg::Pkg hitParsed;
        pErr.clear();
        check(hitBlob.size() < 512 && s2m_wpkg::parse(hitBlob, hitParsed, pErr) && hitParsed.hit &&
                  hitParsed.data.empty() && hitParsed.hash == fHit.hash && hitParsed.size == fHit.size,
              "R6-#3a: sx_out.pkg is tiny hit=1 metadata package without .sav payload");

        // Audit 3 #3: install() wipes wp_cache.* when fulfill_cached fails
        put(r5H / "B/sx_in.pkg", hitBlob);
        put(r5H / "B/wp_cache.txt", "#S2WPC 1 bad\n");
        put(r5H / "B/wp_cache.sav", "corrupt_cache_bytes");
        put(r5H / "B/wp_cache_camp.sav", "corrupt_camp_bytes");
        std::string iReq = "91760000000102", iGuid, iCid, iErr;
        int iKh = -1;
        check(!s2n_join_api_install(&r5b, &iReq, &iGuid, &iKh, &iCid, &iErr),
              "A3-#3: install fails on corrupted cache hit");
        check(!fs::exists(r5H / "B/wp_cache.txt") && !fs::exists(r5H / "B/wp_cache.sav") &&
                  !fs::exists(r5H / "B/wp_cache_camp.sav"),
              "A3-#3: install wipes wp_cache.txt, wp_cache.sav, and wp_cache_camp.sav on cache miss");
    }
    std::printf("%s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
