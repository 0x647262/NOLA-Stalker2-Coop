#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <string>
#include <cwctype>
#include <Windows.h>
#include "s2n_save_api.h"
#include "nola_utf.h"
#include "s2m_savescan_logic.h"

namespace s2n_save
{
static SRWLOCK g_fl = SRWLOCK_INIT;
static std::wstring g_folder = L"SaveGames";

static auto folder() -> std::wstring
{
    AcquireSRWLockShared(&g_fl);
    std::wstring f = g_folder;
    ReleaseSRWLockShared(&g_fl);
    return f;
}

static auto narrow(const std::wstring &w) -> std::string
{
    return nola::utf::w2u(w);
}

static auto saved_dir() -> const std::wstring &
{
    static const std::wstring cached = s2m_savescan::saved_dir_from_env();
    return cached;
}

static auto scan(const std::wstring &dir, std::string &stamp) -> std::wstring
{
    return s2m_savescan::newest_platform(dir, folder(), &stamp);
}

static auto data(const std::wstring &dir, const std::wstring &plat, bool all) -> std::string
{
    if (plat.empty())
        return {};
    std::string out;
    uint64_t bestMt = 0;
    const bool opened =
        s2m_savescan::for_each_file(dir + plat + L"\\" + folder() + L"\\Data\\*.sav", [&](const WIN32_FIND_DATAW &fd) {
            const std::wstring nm(s2m_savescan::sav_stem(fd.cFileName));
            const uint64_t mt = s2m_savescan::mtime_of(fd);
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
            return true;
        });
    return opened ? out : std::string();
}
} // namespace s2n_save

// Pass newest == nullptr to skip scanning Data\*.sav when only dir/stamp/plat are needed.
extern "C" bool s2n_save_api_info(std::string *dir, std::string *stamp, std::string *plat, std::string *newest)
{
    const std::wstring &d = s2n_save::saved_dir();
    if (d.empty())
        return false;
    std::string st;
    std::wstring pl = s2n_save::scan(d, st);
    if (dir)
        *dir = s2n_save::narrow(d);
    if (stamp)
        *stamp = st;
    if (plat)
        *plat = s2n_save::narrow(pl);
    if (newest)
        *newest = s2n_save::data(d, pl, false);
    return true;
}

extern "C" bool s2n_save_api_list(std::string *out)
{
    const std::wstring &d = s2n_save::saved_dir();
    std::string st;
    std::wstring pl = d.empty() ? std::wstring() : s2n_save::scan(d, st);
    *out = s2n_save::data(d, pl, true);
    return true;
}

extern "C" void s2n_save_api_set_folder(const std::wstring *f)
{
    if (!f || f->empty())
        return;
    AcquireSRWLockExclusive(&s2n_save::g_fl);
    s2n_save::g_folder = *f;
    ReleaseSRWLockExclusive(&s2n_save::g_fl);
}

extern "C" bool s2n_save_api_folder(std::wstring *out)
{
    if (!out)
        return false;
    *out = s2n_save::folder();
    return true;
}
