#pragma once
// Save-folder scanning shared by the save modules: where the Saved folder is, which platform folder holds the
// newest campaign, how a save file name maps to a GUID, and a directory lister that all the scanners use.
// Header-only with no engine dependencies, so the offline tests run it against a fixture directory.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>

namespace s2m_savescan
{
inline uint64_t mtime_of(const WIN32_FIND_DATAW &fd)
{
    return (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
}

inline uint64_t size_of(const WIN32_FIND_DATAW &fd)
{
    return (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
}

inline bool is_dir(const WIN32_FIND_DATAW &fd)
{
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// Calls `fn(const WIN32_FIND_DATAW &)` for every entry `pattern` matches, directories included, until it returns
// false. False when the pattern opens nothing (a missing folder counts); true once the walk ran.
template <class F> bool for_each_entry(const std::wstring &pattern, F &&fn)
{
    struct FindGuard
    {
        HANDLE h;
        ~FindGuard()
        {
            FindClose(h);
        }
    };
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const FindGuard guard{h};
    do
    {
        if (!fn(fd))
            break;
    } while (FindNextFileW(h, &fd));
    return true;
}

// for_each_entry without the directories.
template <class F> bool for_each_file(const std::wstring &pattern, F &&fn)
{
    return for_each_entry(pattern, [&](const WIN32_FIND_DATAW &fd) { return is_dir(fd) ? true : fn(fd); });
}

// `<name>.sav` minus its 4-character extension; a name of 4 characters or fewer stays whole.
inline std::wstring_view sav_stem(std::wstring_view name)
{
    return name.size() > 4 ? name.substr(0, name.size() - 4) : name;
}

// `<32 hex digits>.sav`, any case.
inline bool is_guid_sav_name(std::wstring_view nm)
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

// The first 32 characters of a 36-character name, upper-cased, when they are all ASCII hex digits; empty otherwise.
// The last four characters (the extension the folder pattern already matched) are not looked at.
inline std::string upper_guid_prefix(std::wstring_view fn)
{
    if (fn.size() != 36)
        return {};
    std::string guid;
    guid.reserve(32);
    for (size_t i = 0; i < 32; ++i)
    {
        wchar_t c = fn[i];
        if (c >= 0x80 || !std::isxdigit(static_cast<unsigned char>(c)))
            return {};
        guid.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return guid;
}

// GUID stem (as written, 32 characters) of the most recently written `<guid>.sav` in `dataDir` (which ends in a
// separator); the first such file wins a tie. Empty when there is none.
inline std::wstring newest_guid_in(const std::wstring &dataDir)
{
    if (dataDir.empty())
        return {};
    std::wstring best;
    uint64_t bestMt = 0;
    for_each_file(dataDir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
        const std::wstring_view nm = fd.cFileName;
        if (!is_guid_sav_name(nm))
            return true;
        const uint64_t mt = mtime_of(fd);
        if (best.empty() || mt > bestMt)
        {
            best.assign(nm.substr(0, 32));
            bestMt = mt;
        }
        return true;
    });
    return best;
}

// The value of `-SavedDirSuffix=` on a command line (the key matches in any case, the value keeps its case; a
// value may be double-quoted); empty when absent.
inline std::wstring saved_dir_suffix(std::wstring_view cmdLine)
{
    std::wstring lo(cmdLine);
    for (auto &c : lo)
        c = static_cast<wchar_t>(std::towlower(c));
    const std::wstring key = L"-saveddirsuffix=";
    size_t p = lo.find(key);
    if (p == std::wstring::npos)
        return {};
    p += key.size();
    const bool q = p < cmdLine.size() && cmdLine[p] == L'"';
    if (q)
        ++p;
    size_t e = p;
    while (e < cmdLine.size() && (q ? cmdLine[e] != L'"' : (cmdLine[e] != L' ' && cmdLine[e] != L'\t')))
        ++e;
    return std::wstring(cmdLine.substr(p, e - p));
}

// `<localAppData>\Stalker2\Saved[_<suffix>]\`.
inline std::wstring saved_dir_of(std::wstring_view localAppData, std::wstring_view suffix)
{
    std::wstring d(localAppData);
    d += L"\\Stalker2\\Saved";
    if (!suffix.empty())
    {
        d += L'_';
        d += suffix;
    }
    d += L'\\';
    return d;
}

// The running game's Saved folder, with a trailing separator; empty when LOCALAPPDATA is unusable.
inline std::wstring saved_dir_from_env()
{
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0]))
        return {};
    const wchar_t *cl = GetCommandLineW();
    return saved_dir_of(std::wstring_view(buf, n), saved_dir_suffix(cl ? cl : L""));
}

// The platform folder (`STEAM` or `NULL`) under `savedDir` whose `<folder>\CampaignsSave.sav` was written last; the
// first one wins a tie, and empty means neither exists. `stamp`, when given, receives `STEAM=<mtime>:<size>;NULL=...`
// with `-` for a missing file.
inline std::wstring newest_platform(const std::wstring &savedDir, const std::wstring &folder,
                                    std::string *stamp = nullptr)
{
    struct Plat
    {
        const wchar_t *w;
        const char *n;
    };
    static constexpr Plat kPlats[] = {{L"STEAM", "STEAM"}, {L"NULL", "NULL"}};
    std::wstring best;
    uint64_t bestMt = 0;
    if (stamp)
        stamp->clear();
    for (const Plat &pl : kPlats)
    {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        const bool ok = GetFileAttributesExW((savedDir + pl.w + L"\\" + folder + L"\\CampaignsSave.sav").c_str(),
                                             GetFileExInfoStandard, &a) != 0;
        const uint64_t mt =
            (static_cast<uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
        const uint64_t sz = (static_cast<uint64_t>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
        if (stamp)
        {
            if (!stamp->empty())
                *stamp += ";";
            *stamp += pl.n;
            *stamp += "=";
            *stamp += ok ? std::to_string(mt) + ":" + std::to_string(sz) : std::string("-");
        }
        if (ok && (best.empty() || mt > bestMt))
        {
            best = pl.w;
            bestMt = mt;
        }
    }
    return best;
}
} // namespace s2m_savescan
