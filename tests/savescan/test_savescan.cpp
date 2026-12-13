// Save-folder scanning: the shared helper against direct FindFirstFileW loops on a fixture directory with odd
// names (case, bad hex, backups, directories, short and non-ASCII names), plus the real s2n_save module.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "s2m_savescan_logic.h"
#include "s2n_save_api.h"

namespace fs = std::filesystem;

static int g_fail = 0;
static void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok)
        ++g_fail;
}

static std::string narrow(std::wstring_view w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// ---- direct loops: how each scanner walked the folder before they shared a helper ------------------------------

namespace ref
{
bool is_guid_sav_name(const std::wstring &nm)
{
    if (nm.size() != 36)
        return false;
    if (nm[32] != L'.' || std::towlower(nm[33]) != L's' || std::towlower(nm[34]) != L'a' ||
        std::towlower(nm[35]) != L'v')
        return false;
    for (size_t i = 0; i < 32; ++i)
    {
        wchar_t c = nm[i];
        bool hex = (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F') || (c >= L'a' && c <= L'f');
        if (!hex)
            return false;
    }
    return true;
}

std::string newest_guid_in(const std::wstring &ddir)
{
    if (ddir.empty())
        return {};
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((ddir + L"*.sav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    std::wstring best;
    ULONGLONG bm = 0;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm = fd.cFileName;
        if (!is_guid_sav_name(nm))
            continue;
        ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (best.empty() || mt > bm)
        {
            best = nm.substr(0, 32);
            bm = mt;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return narrow(best);
}

// The names the host save scan reports, in order.
std::vector<std::string> sv_scan_names(const std::wstring &wDataDir)
{
    std::vector<std::string> names;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((wDataDir + L"*.sav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return names;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring fn = fd.cFileName;
        if (fn.size() != 36)
            continue;
        bool hexOk = true;
        std::string guid;
        guid.reserve(32);
        for (size_t i = 0; i < 32; ++i)
        {
            wchar_t c = fn[i];
            if (c >= 0x80 || !std::isxdigit(static_cast<unsigned char>(c)))
            {
                hexOk = false;
                break;
            }
            guid.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
        if (!hexOk)
            continue;
        names.push_back(guid);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return names;
}

bool tok_ok(const std::string &s, size_t maxLen)
{
    if (s.empty() || s.size() > maxLen)
        return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-'))
            return false;
    return true;
}

std::string upper_hex32(std::string s)
{
    for (char &c : s)
        if (c >= 'a' && c <= 'f')
            c = static_cast<char>(c - 'a' + 'A');
    return s;
}

// The data-folder GUID set, the NolaMeta entries and the stash backups the meta cleanup looks at.
struct MetaScan
{
    std::set<std::string> data;
    std::vector<std::pair<std::string, uint64_t>> metas;
    std::vector<std::pair<std::wstring, std::string>> baks;
    bool operator==(const MetaScan &) const = default;
};

MetaScan meta_scan(const std::wstring &dataDir, const std::wstring &metaDir, const std::wstring &bakPrefix)
{
    MetaScan r;
    WIN32_FIND_DATAW fd{};
    HANDLE hData = FindFirstFileW((dataDir + L"*.sav").c_str(), &fd);
    if (hData == INVALID_HANDLE_VALUE)
        return r;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring fn = fd.cFileName;
        if (fn.size() <= 4)
            continue;
        std::string stem = narrow(std::wstring_view(fn).substr(0, fn.size() - 4));
        if (tok_ok(stem, 40))
            r.data.insert(upper_hex32(stem));
    } while (FindNextFileW(hData, &fd));
    FindClose(hData);
    HANDLE hMeta = FindFirstFileW((metaDir + L"nola_*.sav").c_str(), &fd);
    if (hMeta != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            std::wstring fn = fd.cFileName;
            if (fn.size() <= 9)
                continue;
            std::string stem = narrow(std::wstring_view(fn).substr(5, fn.size() - 9));
            if (!tok_ok(stem, 40))
                continue;
            ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            r.metas.push_back({upper_hex32(stem), mt});
        } while (FindNextFileW(hMeta, &fd));
        FindClose(hMeta);
    }
    HANDLE hBak = FindFirstFileW((metaDir + bakPrefix + L"*.txt").c_str(), &fd);
    if (hBak != INVALID_HANDLE_VALUE)
    {
        do
        {
            std::wstring fn = fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fn.size() <= bakPrefix.size() + 4)
                continue;
            const std::string stem =
                narrow(std::wstring_view(fn).substr(bakPrefix.size(), fn.size() - bakPrefix.size() - 4));
            r.baks.push_back({fn, upper_hex32(stem)});
        } while (FindNextFileW(hBak, &fd));
        FindClose(hBak);
    }
    return r;
}

std::wstring suffix(const std::wstring &cl)
{
    std::wstring lo = cl;
    for (auto &c : lo)
        c = (wchar_t)std::towlower(c);
    const std::wstring key = L"-saveddirsuffix=";
    size_t p = lo.find(key);
    if (p == std::wstring::npos)
        return {};
    p += key.size();
    bool q = p < cl.size() && cl[p] == L'"';
    if (q)
        ++p;
    size_t e = p;
    while (e < cl.size() && (q ? cl[e] != L'"' : (cl[e] != L' ' && cl[e] != L'\t')))
        ++e;
    return cl.substr(p, e - p);
}

std::wstring saved_dir(const std::wstring &localAppData, const std::wstring &cl)
{
    std::wstring d = localAppData + L"\\Stalker2\\Saved";
    std::wstring s = suffix(cl);
    if (!s.empty())
        d += L"_" + s;
    return d + L"\\";
}

bool stat(const std::wstring &p, ULONGLONG &mt, ULONGLONG &sz)
{
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a))
        return false;
    mt = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    sz = ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return true;
}

std::wstring scan(const std::wstring &dir, const std::wstring &fo, std::string &stamp)
{
    const wchar_t *plats[] = {L"STEAM", L"NULL"};
    std::wstring best;
    ULONGLONG bestMt = 0;
    stamp.clear();
    for (auto *pl : plats)
    {
        ULONGLONG mt = 0, sz = 0;
        bool ok = stat(dir + pl + L"\\" + fo + L"\\CampaignsSave.sav", mt, sz);
        if (!stamp.empty())
            stamp += ";";
        stamp += narrow(pl) + "=" + (ok ? (std::to_string(mt) + ":" + std::to_string(sz)) : std::string("-"));
        if (ok && (best.empty() || mt > bestMt))
        {
            best = pl;
            bestMt = mt;
        }
    }
    return best;
}

std::string data(const std::wstring &dir, const std::wstring &plat, const std::wstring &fo, bool all)
{
    if (plat.empty())
        return {};
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + plat + L"\\" + fo + L"\\Data\\*.sav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    std::string out;
    ULONGLONG bestMt = 0;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm = fd.cFileName;
        if (nm.size() > 4)
            nm.resize(nm.size() - 4);
        ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (all)
        {
            if (!out.empty())
                out += ",";
            out += narrow(nm);
        }
        else if (out.empty() || mt > bestMt)
        {
            out = narrow(nm);
            bestMt = mt;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}
} // namespace ref

// ---- the same questions answered through the shared helper, written the way the call sites use it --------------

namespace shared
{
std::vector<std::string> sv_scan_names(const std::wstring &wDataDir)
{
    std::vector<std::string> names;
    s2m_savescan::for_each_entry(wDataDir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
        if (s2m_savescan::is_dir(fd))
            return true;
        std::string guid = s2m_savescan::upper_guid_prefix(fd.cFileName);
        if (!guid.empty())
            names.push_back(guid);
        return true;
    });
    return names;
}

ref::MetaScan meta_scan(const std::wstring &dataDir, const std::wstring &metaDir, const std::wstring &bakPrefix)
{
    ref::MetaScan r;
    const bool opened = s2m_savescan::for_each_file(dataDir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
        const std::wstring_view fn = fd.cFileName;
        if (fn.size() <= 4)
            return true;
        std::string stem = narrow(s2m_savescan::sav_stem(fn));
        if (ref::tok_ok(stem, 40))
            r.data.insert(ref::upper_hex32(stem));
        return true;
    });
    if (!opened)
        return r;
    s2m_savescan::for_each_file(metaDir + L"nola_*.sav", [&](const WIN32_FIND_DATAW &fd) {
        std::wstring fn = fd.cFileName;
        if (fn.size() <= 9)
            return true;
        std::string stem = narrow(std::wstring_view(fn).substr(5, fn.size() - 9));
        if (!ref::tok_ok(stem, 40))
            return true;
        r.metas.push_back({ref::upper_hex32(stem), s2m_savescan::mtime_of(fd)});
        return true;
    });
    s2m_savescan::for_each_file(metaDir + bakPrefix + L"*.txt", [&](const WIN32_FIND_DATAW &fd) {
        std::wstring fn = fd.cFileName;
        if (fn.size() <= bakPrefix.size() + 4)
            return true;
        const std::string stem =
            narrow(std::wstring_view(fn).substr(bakPrefix.size(), fn.size() - bakPrefix.size() - 4));
        r.baks.push_back({fn, ref::upper_hex32(stem)});
        return true;
    });
    return r;
}
} // namespace shared

// ---- fixture ----------------------------------------------------------------------------------------------------

static void touch(const fs::path &p, uint64_t size, int secs)
{
    {
        std::ofstream f(p, std::ios::binary);
        f << std::string(static_cast<size_t>(size), 'x');
    }
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    ULARGE_INTEGER u;
    u.QuadPart = 133000000000000000ULL + static_cast<uint64_t>(secs) * 10000000ULL;
    FILETIME ft{u.LowPart, u.HighPart};
    SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
}

static const wchar_t *kG1 = L"0123456789abcdef0123456789abcdef.sav"; // lower-case GUID
static const wchar_t *kG2 = L"ABCDEF0123456789ABCDEF0123456789.SAV"; // upper-case name and extension
static const wchar_t *kG3 = L"ABCDEF9999999999ABCDEF9999999999.Sav"; // same write time as kG2

int main()
{
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() / (L"nola_savescan_" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(root, ec);
    const fs::path saved = root / L"Stalker2" / L"Saved";
    const fs::path steam = saved / L"STEAM" / L"SaveGames";
    const fs::path nul = saved / L"NULL" / L"SaveGames";
    const fs::path data = steam / L"Data";
    const fs::path meta = steam / L"NolaMeta";
    fs::create_directories(data, ec);
    fs::create_directories(meta, ec);
    fs::create_directories(nul / L"Data", ec);

    touch(data / kG1, 100, 10);
    touch(data / kG2, 100, 30);
    touch(data / kG3, 100, 30);
    touch(data / L"0123456789abcdef0123456789abcdeg.sav", 10, 100);     // 36 characters, not hex
    touch(data / L"0123456789abcdef0123456789abcdef0.sav", 10, 90);     // 33 hex digits
    touch(data / L"0123456789abcdef0123456789abcde.sav", 10, 80);       // 31 hex digits
    touch(data / L"0123456789abcdef0123456789abcdef.sav.bak", 10, 70);  // backup of kG1
    touch(data / L"11111111111111111111111111111111.sav.bak", 10, 70);  // backup with no save
    touch(data / L"22222222222222222222222222222222.savx", 10, 70);     // extension longer than the pattern
    touch(data / L"0123456789abcdef0123456789abcde\u00e9.sav", 10, 60); // non-ASCII in the hex part
    touch(data / L"CampaignsSave.sav", 10, 20);
    touch(data / L"NOLA_slot-1.sav", 10, 21);
    touch(data / L"my save.sav", 10, 22);
    touch(data / L"x.sav", 10, 23);
    touch(data / L".sav", 10, 24);
    touch(data / (std::wstring(40, L'a') + L".sav"), 10, 25);
    touch(data / (std::wstring(41, L'a') + L".sav"), 10, 26);
    fs::create_directories(data / L"33333333333333333333333333333333.sav", ec); // a folder with a GUID name

    const std::wstring dataDir = data.wstring() + L"\\";
    const std::wstring metaDir = meta.wstring() + L"\\";

    // newest GUID: ties go to the first name in directory order, and non-GUID names never win.
    {
        const std::string want = "ABCDEF0123456789ABCDEF0123456789";
        const std::wstring got = s2m_savescan::newest_guid_in(dataDir);
        check(narrow(got) == want, "newest guid: the first of two equal write times, non-GUID names ignored");
        check(narrow(got) == ref::newest_guid_in(dataDir), "newest guid: matches the direct loop");
        check(got == L"ABCDEF0123456789ABCDEF0123456789", "newest guid keeps the case it was written with");
        check(s2m_savescan::newest_guid_in(L"").empty() && ref::newest_guid_in(L"").empty(),
              "newest guid: empty folder name");
        check(s2m_savescan::newest_guid_in((root / L"missing").wstring() + L"\\").empty(),
              "newest guid: missing folder");
        check(s2m_savescan::newest_guid_in((root / L"Stalker2").wstring() + L"\\").empty(),
              "newest guid: folder without saves");
        check(s2m_savescan::newest_guid_in((nul / L"Data").wstring() + L"\\").empty(), "newest guid: empty Data");
    }

    // name classification
    {
        check(s2m_savescan::is_guid_sav_name(kG1) && s2m_savescan::is_guid_sav_name(kG2) &&
                  s2m_savescan::is_guid_sav_name(kG3),
              "guid name: any hex case, any extension case");
        check(!s2m_savescan::is_guid_sav_name(L"0123456789abcdef0123456789abcdeg.sav") &&
                  !s2m_savescan::is_guid_sav_name(L"0123456789abcdef0123456789abcdef0.sav") &&
                  !s2m_savescan::is_guid_sav_name(L"0123456789abcdef0123456789abcdef.sab") &&
                  !s2m_savescan::is_guid_sav_name(L"0123456789abcdef0123456789abcdef_sav") &&
                  !s2m_savescan::is_guid_sav_name(L"0123456789abcdef0123456789abcde\u00e9.sav") &&
                  !s2m_savescan::is_guid_sav_name(L"0123456789abcdef0123456789abcdef.sav.bak"),
              "guid name: rejects non-hex, wrong length, wrong extension, non-ASCII, backups");
        check(s2m_savescan::upper_guid_prefix(kG1) == "0123456789ABCDEF0123456789ABCDEF" &&
                  s2m_savescan::upper_guid_prefix(kG3) == "ABCDEF9999999999ABCDEF9999999999",
              "guid prefix: upper-cased");
        check(s2m_savescan::upper_guid_prefix(L"0123456789abcdef0123456789abcdeg.sav").empty() &&
                  s2m_savescan::upper_guid_prefix(L"0123456789abcdef0123456789abcde\u00e9.sav").empty() &&
                  s2m_savescan::upper_guid_prefix(L"0123456789abcdef0123456789abcde.sav").empty(),
              "guid prefix: rejects non-hex, non-ASCII and short names");
        check(s2m_savescan::sav_stem(L"abc.sav") == L"abc" && s2m_savescan::sav_stem(L"a.sav") == L"a" &&
                  s2m_savescan::sav_stem(L".sav") == L".sav" && s2m_savescan::sav_stem(L"ab") == L"ab",
              "sav stem: strips four characters, short names stay whole");
    }

    // host save scan names
    {
        const auto want = ref::sv_scan_names(dataDir);
        const auto got = shared::sv_scan_names(dataDir);
        check(got == want, "save scan: same names in the same order as the direct loop");
        std::set<std::string> s(got.begin(), got.end());
        check(got.size() == 3 && s.count("0123456789ABCDEF0123456789ABCDEF") &&
                  s.count("ABCDEF0123456789ABCDEF0123456789") && s.count("ABCDEF9999999999ABCDEF9999999999"),
              "save scan: exactly the three GUID saves, upper-cased");
        check(shared::sv_scan_names((root / L"missing").wstring() + L"\\").empty(), "save scan: missing folder");
        // A walk the visitor stops reports which entry stopped it.
        int seen = 0;
        const bool opened = s2m_savescan::for_each_entry(dataDir + L"*.sav", [&](const WIN32_FIND_DATAW &) {
            ++seen;
            return false;
        });
        check(opened && seen == 1, "walk: the visitor stops the walk");
        check(!s2m_savescan::for_each_entry((root / L"missing").wstring() + L"\\*.sav",
                                            [](const WIN32_FIND_DATAW &) { return true; }),
              "walk: a missing folder reports false");
        int dirs = 0, files = 0;
        s2m_savescan::for_each_entry(dataDir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
            (s2m_savescan::is_dir(fd) ? dirs : files)++;
            return true;
        });
        int onlyFiles = 0;
        s2m_savescan::for_each_file(dataDir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
            onlyFiles += s2m_savescan::is_dir(fd) ? 100 : 1;
            return true;
        });
        check(dirs == 1 && onlyFiles == files, "walk: for_each_file skips the GUID-named folder");
        // A visitor that throws must not leak the find handle.
        {
            DWORD before = 0, after = 0;
            GetProcessHandleCount(GetCurrentProcess(), &before);
            int caught = 0;
            for (int i = 0; i < 200; ++i)
            {
                try
                {
                    s2m_savescan::for_each_entry(dataDir + L"*.sav", [](const WIN32_FIND_DATAW &) -> bool {
                        throw std::runtime_error("visitor");
                    });
                }
                catch (const std::runtime_error &)
                {
                    ++caught;
                }
            }
            GetProcessHandleCount(GetCurrentProcess(), &after);
            check(caught == 200 && after < before + 20, "walk: a throwing visitor still closes the find handle");
        }
    }

    // NolaMeta cleanup inputs
    {
        touch(meta / L"nola_0123456789abcdef0123456789abcdef.sav", 5, 11);
        touch(meta / L"nola_ABCDEF0123456789ABCDEF0123456789.sav", 5, 12);
        touch(meta / L"nola_.sav", 5, 13);
        touch(meta / L"nola_a b.sav", 5, 14);
        touch(meta / L"nola_x.sav.bak", 5, 15);
        touch(meta / L"nola_stash_bak_0123456789abcdef0123456789abcdef.txt", 5, 16);
        touch(meta / L"nola_stash_bak_LATEST.txt", 5, 17);
        touch(meta / L"nola_stash_bak_.txt", 5, 18);
        touch(meta / L"nola_stash_bak_a.txt", 5, 19);
        fs::create_directories(meta / L"nola_dir.sav", ec);
        const std::wstring bak = L"nola_stash_bak_";
        const auto want = ref::meta_scan(dataDir, metaDir, bak);
        const auto got = shared::meta_scan(dataDir, metaDir, bak);
        check(got == want, "meta scan: data set, meta entries and stash backups match the direct loops");
        check(want.data.count("0123456789ABCDEF0123456789ABCDEF") && want.data.count("NOLA_slot-1") &&
                  want.data.count("x") && want.data.count(std::string(40, 'A')) &&
                  !want.data.count(std::string(41, 'A')) && !want.data.count("my save") && want.data.size() == 10,
              "meta scan: token stems are kept, others dropped");
        check(want.metas.size() == 2 && want.baks.size() == 3, "meta scan: fixture counts");
        const auto none = shared::meta_scan((root / L"missing").wstring() + L"\\", metaDir, bak);
        check(none.data.empty() && none.metas.empty() && none.baks.empty(), "meta scan: missing data folder");
    }

    // command line suffix and the Saved folder
    {
        const std::vector<std::wstring> lines = {L"game.exe",
                                                 L"game.exe -SavedDirSuffix=Test",
                                                 L"game.exe -saveddirsuffix=\"a b\" -log",
                                                 L"game.exe -SAVEDDIRSUFFIX=MiXed -x",
                                                 L"game.exe -saveddirsuffix=",
                                                 L"game.exe -saveddirsuffix=\"open",
                                                 L"game.exe -saveddirsuffix=a\tb",
                                                 L"-saveddirsuffix=first -saveddirsuffix=second",
                                                 L""};
        bool same = true, dirSame = true;
        for (const auto &cl : lines)
        {
            same = same && s2m_savescan::saved_dir_suffix(cl) == ref::suffix(cl);
            dirSame = dirSame &&
                      s2m_savescan::saved_dir_of(L"C:\\Users\\x\\AppData\\Local", s2m_savescan::saved_dir_suffix(cl)) ==
                          ref::saved_dir(L"C:\\Users\\x\\AppData\\Local", cl);
        }
        check(same, "suffix: matches the direct parser on every command line");
        check(dirSame, "saved dir: matches the direct composition");
        check(s2m_savescan::saved_dir_suffix(L"game.exe -SAVEDDIRSUFFIX=MiXed -x") == L"MiXed" &&
                  s2m_savescan::saved_dir_suffix(L"game.exe -saveddirsuffix=\"a b\" -log") == L"a b" &&
                  s2m_savescan::saved_dir_suffix(L"game.exe").empty() &&
                  s2m_savescan::saved_dir_suffix(L"game.exe -saveddirsuffix=\"open") == L"open",
              "suffix: key in any case, value keeps its case, quoted values may hold spaces");
        check(s2m_savescan::saved_dir_of(L"C:\\L", L"") == L"C:\\L\\Stalker2\\Saved\\" &&
                  s2m_savescan::saved_dir_of(L"C:\\L", L"T") == L"C:\\L\\Stalker2\\Saved_T\\",
              "saved dir: suffix joins with an underscore, trailing separator");
    }

    // platform choice and the real s2n_save module
    {
        SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());
        const std::wstring fo = L"SaveGames";
        const std::wstring savedDir = root.wstring() + L"\\Stalker2\\Saved\\";
        auto compare = [&](const char *label) {
            std::string refStamp, newStamp;
            const std::wstring refPlat = ref::scan(savedDir, fo, refStamp);
            const std::wstring newPlat = s2m_savescan::newest_platform(savedDir, fo, &newStamp);
            std::string dir, stamp, plat, newest, list;
            const bool ok = s2n_save_api_info(&dir, &stamp, &plat, &newest);
            s2n_save_api_list(&list);
            check(refPlat == newPlat && refStamp == newStamp, std::string(label) + ": platform and stamp match");
            check(s2m_savescan::newest_platform(savedDir, fo) == refPlat,
                  std::string(label) + ": platform without a stamp");
            check(ok && dir == narrow(savedDir) && stamp == refStamp && plat == narrow(refPlat) &&
                      newest == ref::data(savedDir, refPlat, fo, false) &&
                      list == ref::data(savedDir, refPlat, fo, true),
                  std::string(label) + ": s2n_save info and list match the direct loops");
            return std::make_tuple(narrow(refPlat), refStamp, newest, list);
        };
        const fs::path steamCamp = steam / L"CampaignsSave.sav";
        const fs::path nullCamp = nul / L"CampaignsSave.sav";
        touch(steamCamp, 20, 40);
        touch(nullCamp, 30, 40);
        {
            auto r = compare("tie");
            check(std::get<0>(r) == "STEAM", "platform: equal write times go to STEAM");
            check(std::get<2>(r) == "0123456789abcdef0123456789abcdeg",
                  "newest save: the most recently written .sav, GUID or not, name minus four characters");
            check(std::get<3>(r).find("CampaignsSave,") != std::string::npos &&
                      std::get<3>(r).find(",NOLA_slot-1,") != std::string::npos &&
                      std::get<3>(r).find("33333333") == std::string::npos,
                  "save list: every file stem, comma separated, no folders");
        }
        touch(nullCamp, 30, 50);
        {
            auto r = compare("null newer");
            check(std::get<0>(r) == "NULL", "platform: the newer CampaignsSave wins");
        }
        touch(steamCamp, 20, 60);
        {
            auto r = compare("steam newer");
            check(std::get<0>(r) == "STEAM", "platform: the newer CampaignsSave wins (STEAM)");
            check(std::get<1>(r).rfind("STEAM=", 0) == 0 && std::get<1>(r).find(";NULL=") != std::string::npos,
                  "stamp: STEAM first, then NULL");
        }
        fs::remove(steamCamp, ec);
        {
            auto r = compare("steam missing");
            check(std::get<0>(r) == "NULL" && std::get<1>(r).rfind("STEAM=-;NULL=", 0) == 0,
                  "platform: a missing file is '-' in the stamp");
            check(std::get<2>(r).empty(), "newest save: empty when the chosen platform has no Data folder");
        }
        fs::remove(nullCamp, ec);
        {
            auto r = compare("none");
            check(std::get<0>(r).empty() && std::get<1>(r) == "STEAM=-;NULL=-" && std::get<2>(r).empty() &&
                      std::get<3>(r).empty(),
                  "platform: no campaign anywhere gives no platform, no saves");
        }
    }

    fs::remove_all(root, ec);
    std::printf("%s\n", g_fail ? "FAILED" : "ALL PASS");
    return g_fail ? 1 : 0;
}
