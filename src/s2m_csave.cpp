#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nola_seh.h"
#include "nola_utf.h"
#include "s2m_csave.h"
#include "s2m_vault.h"
#include "s2n_offsets.h"
#include "s2n_save_api.h"
#include "s2x.h"
#include "s2x_hot.h"

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

const uint32_t kCmGlobal = 0xa2c8690;
const uint32_t kSlmGlobal = 0xa2c8698;
using s2n::off::kCmCount;
using s2n::off::kCmCur;
using s2n::off::kCmPath;
using s2n::off::kCmWriteAgain;
using s2n::off::kCmWriting;
using s2n::off::kSlmPath;
const uint32_t kAssign = 0x21c034;
const uint32_t kReread = 0x31ea550;
const uint32_t kNewest = 0x33ab358;
const uint8_t kAssignPro[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce,
                              0x48, 0x39, 0xd1, 0x74, 0x34, 0x44, 0x8b, 0x46, 0x0c};
const uint8_t kRereadPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55,
                              0x53, 0x48, 0x83, 0xec, 0x68, 0x48, 0x89, 0xd6, 0x48, 0x89, 0xcf};
const uint8_t kNewestPro[] = {0x56, 0x44, 0x8b, 0x89, 0x48, 0x01, 0x00, 0x00, 0x45, 0x85,
                              0xc9, 0x0f, 0x8e, 0x91, 0x00, 0x00, 0x00, 0x45, 0x31, 0xc0};

struct FStr
{
    wchar_t *data;
    int32_t num;
    int32_t max;
};

struct Dlg
{
    uint64_t p;
    int32_t i;
    int32_t pad;
};

using AssignFn = void *(*)(void *, const void *);
using RereadFn = void (*)(uint64_t, Dlg *);
using NewestFn = uint64_t (*)(uint64_t, int32_t *);

struct St
{
    bool tried = false, codeOk = false, newestOk = false;
    bool haveNormal = false;
    bool legacyActive = false;
    bool migrateChecked = false;
    bool seedChecked = false;
    std::wstring normal, coopHost, coopClient, coopDir, legacyPath;
    csx::Store active = csx::Store::normal;
    bool hasOv = false;
    csx::Store ov = csx::Store::normal;
    csx::Store apiWant = csx::Store::normal;
    bool pending = false;
    double pendAt = 0;
    bool timedOut = false;
    csx::Block lastBlock = csx::Block::ok;
    csx::Store lastWant = csx::Store::normal;
    int switches = 0, fails = 0;
    bool loggedIn = false;
    std::string lastNote;
    bool exiting = false;
    double exitAt = 0;
};

St &S()
{
    static St s;
    return s;
}

uint64_t global(uint32_t rva)
{
    uint64_t v = 0;
    rd_seh(exe() + rva, &v, 8);
    return v;
}

bool fstr_read(uint64_t at, std::wstring &out)
{
    out.clear();
    FStr f{};
    if (!rd_seh(reinterpret_cast<void *>(at), &f, sizeof f))
        return false;
    if (f.num < 0 || f.num > 520 || f.max < f.num)
        return false;
    if (f.num == 0 || !f.data)
        return true;
    std::vector<wchar_t> b((size_t)f.num);
    if (!rd_seh(f.data, b.data(), b.size() * sizeof(wchar_t)))
        return false;
    if (b.back() != 0)
        return false;
    out.assign(b.data(), b.size() - 1);
    return true;
}

bool call_assign(void *dst, const FStr *src)
{
    __try
    {
        reinterpret_cast<AssignFn>(exe() + kAssign)(dst, src);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool call_reread(uint64_t cm)
{
    Dlg d{0, 0, 0};
    __try
    {
        reinterpret_cast<RereadFn>(exe() + kReread)(cm, &d);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool call_newest(uint64_t cm, uint64_t &save)
{
    __try
    {
        save = reinterpret_cast<NewestFn>(exe() + kNewest)(cm, nullptr);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool fstr_assign(uint64_t at, const std::wstring &v)
{
    std::vector<wchar_t> b(v.begin(), v.end());
    b.push_back(0);
    FStr f{b.data(), (int32_t)b.size(), (int32_t)b.size()};
    if (!call_assign(reinterpret_cast<void *>(at), &f))
        return false;
    std::wstring back;
    return fstr_read(at, back) && back == v;
}

std::string narrow(const std::wstring &w)
{
    return nola::utf::w2u(w);
}

using nola::lf_q;

const std::wstring &name_of(csx::Store s)
{
    switch (s)
    {
    case csx::Store::coop_host:
        return S().coopHost;
    case csx::Store::coop_client:
        return S().coopClient;
    case csx::Store::normal:
    default:
        return S().normal;
    }
}

const std::wstring &active_path()
{
    St &s = S();
    if (s.legacyActive && !s.legacyPath.empty())
        return s.legacyPath;
    return name_of(s.active);
}

void install()
{
    St &s = S();
    s.tried = true;
    bool a = eq_seh(exe() + kAssign, kAssignPro, sizeof kAssignPro);
    bool r = eq_seh(exe() + kReread, kRereadPro, sizeof kRereadPro);
    s.codeOk = a && r;
    s.newestOk = eq_seh(exe() + kNewest, kNewestPro, sizeof kNewestPro);
    x0::logf(s.codeOk ? x0::LogLevel::Info : x0::LogLevel::Warn,
             "csave.install ok=%d assign_ok=%d reread_ok=%d newest_ok=%d assign=0x%x reread=0x%x newest=0x%x",
             s.codeOk ? 1 : 0, a ? 1 : 0, r ? 1 : 0, s.newestOk ? 1 : 0, kAssign, kReread, kNewest);
}

void folder_push_path(const std::wstring &p)
{
    std::wstring f = csx::folder_of(p);
    if (!f.empty())
        s2n_save_api_set_folder(&f);
}

void folder_push(csx::Store st)
{
    folder_push_path(name_of(st));
}

bool is_win_dir(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool file_mtime(const std::wstring &p, ULONGLONG &mt)
{
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    mt = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    return true;
}

bool resolve_plat_roots(std::wstring &savedDir, std::vector<std::wstring> &plats)
{
    savedDir.clear();
    plats.clear();
    std::string dir, stamp, plat;
    if (!s2n_save_api_info(&dir, &stamp, &plat, nullptr) || dir.empty())
        return false;
    savedDir = nola::utf::u2w(dir);
    if (!savedDir.empty() && !csx::is_sep(savedDir.back()))
        savedDir.push_back(L'\\');
    if (is_win_dir(savedDir + L"STEAM"))
        plats.push_back(L"STEAM");
    if (is_win_dir(savedDir + L"NULL"))
        plats.push_back(L"NULL");
    if (plats.empty())
        plats.push_back(plat.empty() ? L"STEAM" : nola::utf::u2w(plat));
    return true;
}

void run_legacy_migration(const std::wstring &coopDir)
{
    if (coopDir.empty())
        return;
    std::wstring savedDir;
    std::vector<std::wstring> plats;
    if (!resolve_plat_roots(savedDir, plats))
        return;
    for (const auto &pl : plats)
    {
        csx::MigrateResult r = csx::migrate_legacy_flat_to_host(savedDir + pl + L"\\" + coopDir);
        if (r.needed)
            x0::logf(r.ok ? x0::LogLevel::Info : x0::LogLevel::Warn, "csave.migrate ok=%d files=%d failed=%d plat=%s",
                     r.ok ? 1 : 0, r.files, r.failed, narrow(pl).c_str());
    }
}

// Copies the normal saves into an empty Host store once (see csx::seed_host_from_vanilla). Runs on the game thread
// after the legacy migration and before anything reads the Host store: the vault only looks at Host\ once the store
// is active, and the cloud restore writes NolaMeta\ only, so the order against it does not matter.
void run_vanilla_seed()
{
    St &s = S();
    if (s.seedChecked || x0::fi("csaveseed", 1) != 1 || s.coopHost.empty() || s.normal.empty())
        return;
    std::wstring savedDir;
    std::vector<std::wstring> plats;
    if (!resolve_plat_roots(savedDir, plats))
        return;
    s.seedChecked = true;
    const std::wstring normalRel = csx::norm_rel(s.normal);
    const std::wstring hostRel = csx::norm_rel(s.coopHost);
    // One deadline for every platform: the whole seed stays below the hang watchdog's first stage.
    csx::SeedLimits lim;
    lim.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
    for (const auto &pl : plats)
    {
        const auto t0 = GetTickCount64();
        const csx::SeedResult r = csx::seed_host_from_vanilla(savedDir + pl + L"\\" + normalRel,
                                                              savedDir + pl + L"\\" + hostRel + L"\\", lim);
        if (r.why == csx::SeedWhy::already_seeded || r.why == csx::SeedWhy::no_source)
            continue;
        const bool bad = r.why != csx::SeedWhy::copied && r.why != csx::SeedWhy::host_has_saves;
        x0::logf(bad ? x0::LogLevel::Warn : x0::LogLevel::Info,
                 "csave.seed ok=%d why=%s plat=%s files=%d failed=%d candidates=%d bytes=%llu partial=%d "
                 "reparse_root=%d skipped_reparse=%d marker=%d ms=%llu",
                 bad ? 0 : 1, csx::seed_why_name(r.why), narrow(pl).c_str(), r.files, r.failed, r.candidates,
                 static_cast<unsigned long long>(r.bytes), r.partial ? 1 : 0, r.reparse_root ? 1 : 0, r.skipped_reparse,
                 r.marker ? 1 : 0, static_cast<unsigned long long>(GetTickCount64() - t0));
    }
}

csx::Store wanted();

void prepare_store_dirs(csx::Store to)
{
    if (to == csx::Store::normal)
        return;
    St &s = S();
    if (to == csx::Store::coop_host)
    {
        run_legacy_migration(s.coopDir);
        run_vanilla_seed();
        s2m_vault::cloud_restore_on_boot();
    }
    std::wstring savedDir;
    std::vector<std::wstring> plats;
    if (!resolve_plat_roots(savedDir, plats))
        return;
    const std::wstring rel = csx::folder_of(name_of(to));
    for (const auto &pl : plats)
        csx::ensure_store_dirs(savedDir + pl, rel);
}

bool capture(uint64_t cm, uint64_t slm)
{
    St &s = S();
    std::string d = x0::fs("coopsavedir", "SaveGamesNOLA");
    std::wstring dir = nola::utf::u2w(d);
    if (s.haveNormal && (dir == s.coopDir || s.active != csx::Store::normal))
        return !s.coopHost.empty() && !s.coopClient.empty();
    bool firstCapture = !s.haveNormal;
    if (firstCapture)
    {
        std::wstring seen, b;
        if (!fstr_read(cm + kCmPath, seen) || !fstr_read(slm + kSlmPath, b) || seen.empty() || seen != b)
            return false;
        const wchar_t sep = csx::is_sep(seen.back()) ? seen.back() : L'\\';
        csx::Store det = csx::detect_store(seen, dir);
        if (det != csx::Store::normal)
        {
            s.normal = L"SaveGames" + std::wstring(1, sep);
            s.active = det;
            x0::logf("csave.capture act=already_coop store=%s path=%s normal=%s", csx::store_name(det),
                     lf_q(narrow(seen)).c_str(), lf_q(narrow(s.normal)).c_str());
        }
        else if (csx::is_legacy_flat(seen, dir))
        {
            s.normal = L"SaveGames" + std::wstring(1, sep);
            s.active = csx::Store::normal;
            s.legacyActive = true;
            s.legacyPath = seen;
            x0::logf("csave.capture act=already_legacy path=%s normal=%s", lf_q(narrow(seen)).c_str(),
                     lf_q(narrow(s.normal)).c_str());
        }
        else
        {
            s.normal = seen;
        }
        s.haveNormal = true;
    }
    std::wstring cpHost, cpClient;
    if (!csx::store_path(s.normal, dir, csx::Store::coop_host, cpHost) ||
        !csx::store_path(s.normal, dir, csx::Store::coop_client, cpClient))
    {
        if (s.lastNote != d)
        {
            s.lastNote = d;
            x0::logf(x0::LogLevel::Warn, "csave.config ok=0 why=invalid_dir dir=%s", lf_q(d).c_str());
        }
        s.coopHost.clear();
        s.coopClient.clear();
        s.coopDir = dir;
        return false;
    }
    s.coopHost = cpHost;
    s.coopClient = cpClient;
    s.coopDir = dir;
    if (firstCapture)
        folder_push_path(active_path());
    if (!s.migrateChecked)
    {
        s.migrateChecked = true;
        run_legacy_migration(dir);
        // Hosting is the default, so the Host store is about to be used: seed it now instead of at the first switch.
        // Without the host default it waits for the first switch to the Host store.
        if (x0::fi("hostdefault", 1) == 1 || wanted() == csx::Store::coop_host)
            run_vanilla_seed();
    }
    return true;
}

csx::Probe probe(uint64_t cm, uint64_t slm)
{
    St &s = S();
    csx::Probe p;
    p.pending = s.pending;
    p.objs = cm != 0 && slm != 0;
    if (!p.objs)
        return p;
    std::wstring a, b;
    const std::wstring &cur = active_path();
    p.paths_match = fstr_read(cm + kCmPath, a) && fstr_read(slm + kSlmPath, b) && a == cur && b == cur;
    rd_seh(reinterpret_cast<void *>(cm + kCmCount), &p.campaigns, 4);
    if (p.campaigns > 0 || s.switches > 0)
        s.loggedIn = true;
    p.logged_in = s.loggedIn;
    rd_seh(reinterpret_cast<void *>(cm + kCmWriting), &p.writing, 1);
    rd_seh(reinterpret_cast<void *>(cm + kCmWriteAgain), &p.write_again, 1);
    p.pawn = !s.exiting && x0::first_of(L"BP_Stalker2Character_C").valid();
    return p;
}

bool do_switch(uint64_t cm, uint64_t slm, csx::Store to)
{
    St &s = S();
    prepare_store_dirs(to);
    const std::wstring &from = active_path();
    const std::wstring &dst = name_of(to);
    bool c1 = fstr_assign(cm + kCmPath, dst);
    bool c2 = c1 && fstr_assign(slm + kSlmPath, dst);
    if (!c1 || !c2)
    {
        bool r1 = fstr_assign(cm + kCmPath, from);
        bool r2 = fstr_assign(slm + kSlmPath, from);
        ++s.fails;
        x0::logf(x0::LogLevel::Warn, "csave.switch ok=0 from=%s to=%s cm_ok=%d slm_ok=%d restore_cm=%d restore_slm=%d",
                 csx::store_name(s.active), csx::store_name(to), c1 ? 1 : 0, c2 ? 1 : 0, r1 ? 1 : 0, r2 ? 1 : 0);
        if (!r1 || !r2)
            s.codeOk = false;
        return false;
    }
    if (!call_reread(cm))
    {
        fstr_assign(cm + kCmPath, from);
        fstr_assign(slm + kSlmPath, from);
        ++s.fails;
        s.codeOk = false;
        x0::log(x0::LogLevel::Error, "csave.switch ok=0 why=reread_exception");
        return false;
    }
    csx::Store was = s.active;
    s.active = to;
    s.legacyActive = false;
    s.legacyPath.clear();
    s.pending = true;
    s.pendAt = x0::now();
    s.timedOut = false;
    ++s.switches;
    folder_push(to);
    int32_t n = -1, cur = 0;
    rd_seh(reinterpret_cast<void *>(cm + kCmCount), &n, 4);
    rd_seh(reinterpret_cast<void *>(cm + kCmCur), &cur, 4);
    x0::logf("csave.switch ok=1 from=%s to=%s path=%s campaigns=%d cur=%d", csx::store_name(was), csx::store_name(to),
             lf_q(narrow(dst)).c_str(), (int)n, (int)cur);
    return true;
}

csx::Store wanted()
{
    St &s = S();
    bool on = x0::fi("coopsaves", 1) == 1;
    return csx::want(on, s.hasOv, s.ov, s.apiWant);
}

void step()
{
    St &s = S();
    if (!s.tried)
        install();
    if (!s.codeOk)
        return;
    uint64_t cm = global(kCmGlobal), slm = global(kSlmGlobal);
    if (s.pending && cm)
    {
        int32_t n = 0;
        rd_seh(reinterpret_cast<void *>(cm + kCmCount), &n, 4);
        if (n > 0)
        {
            s.pending = false;
            int32_t cur = 0;
            rd_seh(reinterpret_cast<void *>(cm + kCmCur), &cur, 4);
            x0::logf("csave.index ok=1 store=%s campaigns=%d cur=%d", csx::store_name(s.active), (int)n, (int)cur);
        }
        else
        {
            double elapsed = x0::now() - s.pendAt;
            bool absent = false;
            std::string dir, stamp, plat, newest;
            if (s2n_save_api_info(&dir, &stamp, &plat, &newest))
                absent = plat.empty();
            const double cap = absent ? 2.0 : 5.0;
            if (!s.timedOut && elapsed >= cap)
            {
                s.timedOut = true;
                s.pending = false;
                x0::logf(x0::LogLevel::Warn, "csave.index ok=0 why=%s store=%s elapsed_s=%.1f",
                         absent ? "missing_campaigns_sav" : "empty_campaigns_sav", csx::store_name(s.active), elapsed);
            }
        }
    }
    if (s.exiting && x0::now() - s.exitAt > 60 && x0::first_of(L"BP_Stalker2Character_C").valid())
    {
        s.exiting = false;
        x0::log("csave.exit_stale elapsed_s=60 act=wait_main_menu");
    }
    if (!cm || !slm || !capture(cm, slm))
        return;
    csx::Store w = wanted();
    if (w == s.active && !s.legacyActive)
    {
        s.lastBlock = csx::Block::ok;
        if (s.exiting && !s.pending)
            s.exiting = false;
        return;
    }
    csx::Probe p = probe(cm, slm);
    csx::Block b = csx::safe(p);
    if (b != csx::Block::ok)
    {
        if (b != s.lastBlock || w != s.lastWant)
            x0::logf("csave.wait to=%s why=%s", csx::store_name(w), lf_q(csx::block_name(b)).c_str());
        s.lastBlock = b;
        s.lastWant = w;
        return;
    }
    s.lastBlock = csx::Block::ok;
    s.lastWant = w;
    do_switch(cm, slm, w);
}

std::string status_line()
{
    St &s = S();
    char b[480];
    std::snprintf(b, sizeof b,
                  "csave: store=%s want=%s ready=%d code=%s normal=%s host=%s client=%s driver=%s switches=%d fails=%d "
                  "wait=%s",
                  csx::store_name(s.active), csx::store_name(wanted()), (int)x0::save_store_ready(),
                  s.codeOk ? "ok" : (s.tried ? "no" : "?"), narrow(s.normal).c_str(), narrow(s.coopHost).c_str(),
                  narrow(s.coopClient).c_str(), s.hasOv ? "cmd" : "menu", s.switches, s.fails,
                  csx::block_name(s.lastBlock));
    return b;
}

void csave_init()
{
    x0::hot::handoff::register_capturer(
        [](x0::hot::HotSessionHandoff &h) { h.csave_store = static_cast<int>(S().active); });
    const auto &h = x0::hot::handoff::take();
    if (h.active || h.csave_store != 0)
    {
        const int st = std::clamp(h.csave_store, 0, 2);
        S().apiWant = static_cast<csx::Store>(st);
        x0::logf("csave.hot_restore want=%s", csx::store_name(S().apiWant));
        if (x0::on_game_thread())
            step();
    }
    x0::every(x0::Mod::save, "csave", x0::Rate::t1000, [] { step(); });
    x0::cmd(x0::Mod::save, "savestore", [](const std::vector<std::string> &args) {
        St &s = S();
        std::string a = args.size() < 2 ? "status" : args[1];
        if (a == "normal")
        {
            s.hasOv = true;
            s.ov = csx::Store::normal;
            step();
        }
        else if (a == "coop_host" || a == "coop" || a == "host")
        {
            s.hasOv = true;
            s.ov = csx::Store::coop_host;
            step();
        }
        else if (a == "coop_client" || a == "client")
        {
            s.hasOv = true;
            s.ov = csx::Store::coop_client;
            step();
        }
        else if (a == "auto")
        {
            s.hasOv = false;
            step();
        }
        else if (a != "status")
            return std::string("usage: savestore [normal|coop_host|coop_client|auto|status]");
        return status_line();
    });
    x0::status(x0::Mod::save, [] { return status_line(); });
}

::x0::ModReg g_csave_reg(::x0::Mod::save, "csave", &csave_init);
} // namespace

namespace s2m_csave
{
void want_store(csx::Store st)
{
    St &s = S();
    s.apiWant = st;
    if (x0::on_game_thread())
        step();
}

csx::Store active_store()
{
    return S().active;
}

bool reread_active()
{
    St &s = S();
    if (!s.tried)
        install();
    uint64_t cm = global(kCmGlobal);
    if (!s.codeOk || !cm || s.pending)
        return false;
    if (!call_reread(cm))
    {
        s.codeOk = false;
        x0::log(x0::LogLevel::Error, "csave.reread ok=0 why=reread_exception");
        return false;
    }
    s.pending = true;
    s.pendAt = x0::now();
    s.timedOut = false;
    x0::logf("csave.reread ok=1 store=%s", csx::store_name(s.active));
    return true;
}

bool active_store_dir(std::wstring &out)
{
    out.clear();
    const std::wstring rel = csx::norm_rel(active_path());
    if (rel.empty())
        return false;
    std::string dir, stamp, plat;
    if (!s2n_save_api_info(&dir, &stamp, &plat, nullptr) || dir.empty())
        return false;
    std::wstring savedDir = nola::utf::u2w(dir);
    if (!savedDir.empty() && !csx::is_sep(savedDir.back()))
        savedDir.push_back(L'\\');
    std::wstring chosen;
    if (!plat.empty())
    {
        chosen = nola::utf::u2w(plat);
    }
    else
    {
        std::wstring sd;
        std::vector<std::wstring> plats;
        if (!resolve_plat_roots(sd, plats) || plats.empty())
            return false;
        const std::wstring normRel = csx::norm_rel(S().normal).empty() ? L"SaveGames" : csx::norm_rel(S().normal);
        ULONGLONG bestMt = 0;
        for (const auto &pl : plats)
        {
            ULONGLONG mt = 0;
            if (file_mtime(savedDir + pl + L"\\" + normRel + L"\\CampaignsSave.sav", mt) &&
                (chosen.empty() || mt > bestMt))
            {
                chosen = pl;
                bestMt = mt;
            }
        }
        if (chosen.empty())
            chosen = plats.front();
    }
    if (!csx::ensure_store_dirs(savedDir + chosen, rel))
        return false;
    out = savedDir + chosen + L"\\" + rel + L"\\";
    return true;
}
} // namespace s2m_csave

namespace x0
{
SaveStore save_store()
{
    return S().active == csx::Store::normal ? SaveStore::normal : SaveStore::coop;
}

void save_store_world_exit()
{
    St &s = S();
    s.exiting = true;
    s.exitAt = x0::now();
}

bool save_store_ready()
{
    St &s = S();
    return !s.pending && s.haveNormal && !s.legacyActive && wanted() == s.active;
}

bool save_store_switching()
{
    St &s = S();
    return s.codeOk && s.haveNormal && (s.pending || s.legacyActive || wanted() != s.active);
}

int save_store_has_save()
{
    St &s = S();
    if (!s.tried)
        install();
    uint64_t cm = global(kCmGlobal);
    if (!s.newestOk || !cm || s.pending)
        return -1;
    uint64_t save = 0;
    if (!call_newest(cm, save))
        return -1;
    return save ? 1 : 0;
}

int save_store_campaign_slot()
{
    St &s = S();
    if (!s.tried)
        install();
    uint64_t cm = global(kCmGlobal);
    if (!s.codeOk || !cm || s.pending || save_store_switching())
        return -1;
    int32_t n = 0, cur = -1;
    if (!rd_seh(reinterpret_cast<void *>(cm + kCmCount), &n, 4))
        return -1;
    if (!rd_seh(reinterpret_cast<void *>(cm + kCmCur), &cur, 4))
        return -1;
    if (n <= 0 || cur < 0 || cur >= n)
        return -1;
    return static_cast<int>(cur);
}
} // namespace x0
