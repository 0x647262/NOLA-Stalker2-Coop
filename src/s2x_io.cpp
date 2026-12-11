#include "s2x_int.h"
#include "s2x_io.h"
#include "s2x_overlay_logic.h"
#include <algorithm>
#include "s2x_fr.h"
#include "nola_diag.h"
#include "nola_hash.h"
#include "nola_utf.h"
#include "nola_zlib.h"
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_set>
#include <utility>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace
{
using OodleDecFn = bool (*)(const void *src, size_t srcLen, void *dst, size_t rawLen);
constinit std::atomic<OodleDecFn> g_oodleDec{nullptr};
} // namespace

extern "C" void s2x_io_set_oodle_dec(bool (*fn)(const void *src, size_t srcLen, void *dst, size_t rawLen))
{
    g_oodleDec.store(fn, std::memory_order_release);
}

namespace x0
{
namespace
{
struct DiagLogSink
{
    DiagLogSink()
    {
        ::nola::diag::set_log([](const std::string &s) {
            if (in::off_game_thread())
                post([s] { in::log_direct(LogLevel::Debug, s); });
            else
                in::log_direct(LogLevel::Debug, s);
        });
        ::nola::diag::set_summary_log([](const std::string &s) {
            if (in::off_game_thread())
                post([s] { in::log_direct(LogLevel::Info, s); });
            else
                in::log_direct(LogLevel::Info, s);
        });
    }
} g_diagLogSink;
} // namespace
} // namespace x0

namespace x0::in
{
std::string w2u(std::wstring_view w)
{
    return nola::utf::w2u(w);
}
std::wstring u2w(std::string_view s)
{
    return nola::utf::u2w(s);
}

LogSink &log_sink()
{
    static LogSink s;
    return s;
}

namespace
{
struct RoleState
{
    bool init = false;
    std::string role;
    std::wstring dir;
    std::atomic<const std::string *> cur{nullptr};
};
const std::string kRoleHost = "host";
const std::string kRoleClient = "client";
std::vector<std::pair<Mod, RoleCb>> &role_cbs()
{
    static std::vector<std::pair<Mod, RoleCb>> v;
    return v;
}
RoleState &rs()
{
    static RoleState r;
    return r;
}
bool file_ok(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool dir_ok(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}
void ensure_dir_tree(const std::wstring &dir)
{
    if (dir.empty())
        return;
    std::wstring cur;
    cur.reserve(dir.size());
    for (size_t i = 0; i < dir.size(); ++i)
    {
        wchar_t c = dir[i];
        cur.push_back(c);
        if (c == L'\\' || c == L'/')
        {
            if (cur.size() > 3)
                CreateDirectoryW(cur.c_str(), nullptr);
        }
    }
    if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/')
        CreateDirectoryW(cur.c_str(), nullptr);
}
bool skip_migrate_name(const std::wstring &name)
{
    std::wstring low = name;
    for (auto &c : low)
        if (c >= L'A' && c <= L'Z')
            c = (wchar_t)(c - L'A' + L'a');
    if (low == L"in.json" || low == L"out.json" || low == L"state.json" || low == L"s2cmd.txt")
        return true;
    if (low.size() >= 4 && low.compare(low.size() - 4, 4, L".tmp") == 0)
        return true;
    if (low.size() >= 4 && low.compare(low.size() - 4, 4, L".bak") == 0)
        return true;
    if (low.find(L".bak-") != std::wstring::npos || low.find(L".pre-") != std::wstring::npos)
        return true;
    return false;
}
void migrate_legacy_bridge(const std::wstring &dstDir)
{
    const std::wstring legacy = L"C:\\nola_bridge\\";
    if (_wcsicmp(dstDir.c_str(), legacy.c_str()) == 0)
        return;
    if (!dir_ok(L"C:\\nola_bridge"))
        return;
    const std::wstring marker = dstDir + L".migrated";
    if (file_ok(marker))
        return;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((legacy + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            std::wstring name(fd.cFileName);
            if (skip_migrate_name(name))
                continue;
            CopyFileW((legacy + name).c_str(), (dstDir + name).c_str(), TRUE);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    HANDLE mh = CreateFileW(marker.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                            nullptr);
    if (mh != INVALID_HANDLE_VALUE)
    {
        const char msg[] = "migrated from C:\\nola_bridge\\\n";
        DWORD wr = 0;
        WriteFile(mh, msg, (DWORD)(sizeof(msg) - 1), &wr, nullptr);
        CloseHandle(mh);
    }
}
std::wstring env(const wchar_t *n, bool &has)
{
    wchar_t b[2048];
    DWORD r = GetEnvironmentVariableW(n, b, 2048);
    has = r > 0 && r < 2048;
    return has ? std::wstring(b, r) : std::wstring();
}
void role_init()
{
    auto &r = rs();
    if (r.init)
        return;
    r.init = true;
    bool has = false;
    std::wstring e = env(L"S2_BRIDGE", has);
    if (has)
    {
        r.dir = e;
        if (!r.dir.empty() && r.dir.back() != L'\\' && r.dir.back() != L'/')
            r.dir.push_back(L'\\');
        ensure_dir_tree(r.dir);
    }
    else
    {
        bool hasLocal = false;
        std::wstring local = env(L"LOCALAPPDATA", hasLocal);
        if (hasLocal && !local.empty())
        {
            if (local.back() != L'\\' && local.back() != L'/')
                local.push_back(L'\\');
            r.dir = local + L"Stalker2\\Saved\\NOLA\\";
            ensure_dir_tree(r.dir);
            migrate_legacy_bridge(r.dir);
        }
        else
        {
            r.dir = L"C:\\nola_bridge\\";
        }
    }
    std::wstring er = env(L"S2_ROLE", has);
    if (has)
        r.role = w2u(er);
    else
    {
        r.role = "host";
        std::string t;
        if (read_text(r.dir + L"role.txt", t))
        {
            size_t nl = t.find('\n');
            std::string l = t.substr(0, nl);
            std::string o;
            for (char c : l)
                if (!(c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'))
                    o += c;
            if (!o.empty())
                r.role = o;
        }
    }
    r.cur = &r.role;
}
} // namespace
void set_role_for_test(const std::string &r, const std::wstring &dir)
{
    auto &s = rs();
    s.init = true;
    s.role = r;
    s.dir = dir;
    s.cur = &s.role;
}

thread_local int tl_io_error = 0;

bool read_all(const std::wstring &path, std::string &out)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
    {
        tl_io_error = (int)GetLastError();
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz))
    {
        tl_io_error = (int)GetLastError();
        CloseHandle(h);
        return false;
    }
    if (sz.QuadPart < 0 || sz.QuadPart > (1LL << 30))
    {
        tl_io_error = ERROR_FILE_TOO_LARGE;
        CloseHandle(h);
        return false;
    }
    size_t need = (size_t)sz.QuadPart;
    out.resize(need);
    size_t off = 0;
    while (off < need)
    {
        DWORD got = 0;
        DWORD want = (DWORD)std::min<size_t>(need - off, 1u << 30);
        BOOL ok = ReadFile(h, out.data() + off, want, &got, nullptr);
        if (!ok || got == 0)
        {
            tl_io_error = ok ? ERROR_HANDLE_EOF : (int)GetLastError();
            out.clear();
            CloseHandle(h);
            return false;
        }
        off += got;
    }
    CloseHandle(h);
    tl_io_error = 0;
    return true;
}

static bool write_raw(const std::wstring &path, std::string_view bytes, DWORD disp, bool append, bool flush = false)
{
    HANDLE h = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr, disp,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
    {
        tl_io_error = (int)GetLastError();
        return false;
    }
    size_t off = 0;
    bool ok = true;
    while (off < bytes.size())
    {
        DWORD put = 0;
        DWORD want = (DWORD)std::min<size_t>(bytes.size() - off, 1u << 30);
        BOOL wr = WriteFile(h, bytes.data() + off, want, &put, nullptr);
        if (!wr || put == 0)
        {
            tl_io_error = wr ? ERROR_WRITE_FAULT : (int)GetLastError();
            ok = false;
            break;
        }
        off += put;
    }
    if (ok && flush && !FlushFileBuffers(h))
    {
        tl_io_error = (int)GetLastError();
        ok = false;
    }
    CloseHandle(h);
    if (ok)
        tl_io_error = 0;
    return ok;
}

bool write_atomic(const std::wstring &path, std::string_view bytes)
{
    static std::atomic<uint64_t> seq{0};
    const uint64_t s = seq.fetch_add(1, std::memory_order_relaxed);
    std::wstring tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                       std::to_wstring(GetCurrentThreadId()) + L"." + std::to_wstring(s) + L".tmp";
    if (!write_raw(tmp, bytes, CREATE_ALWAYS, false, false))
    {
        int err = tl_io_error;
        DeleteFileW(tmp.c_str());
        tl_io_error = err;
        return false;
    }
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        tl_io_error = 0;
        return true;
    }
    DWORD mvErr = GetLastError();
    if (ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr))
    {
        tl_io_error = 0;
        return true;
    }
    DWORD rpErr = GetLastError();
    DeleteFileW(tmp.c_str());
    tl_io_error = (int)(rpErr == ERROR_FILE_NOT_FOUND ? mvErr : rpErr);
    return false;
}

static std::string to_crlf(std::string_view t)
{
    std::string o;
    o.reserve(t.size() + t.size() / 16);
    char prev = 0;
    for (char c : t)
    {
        if (c == '\n' && prev != '\r')
            o += '\r';
        o += c;
        prev = c;
    }
    return o;
}

std::string tsv_unescape(std::string_view v)
{
    if (v.find('\\') == std::string_view::npos)
        return std::string(v);
    std::string o;
    o.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (v[i] == '\\' && i + 1 < v.size())
        {
            char n = v[i + 1];
            if (n == '\\')
            {
                o += '\\';
                ++i;
                continue;
            }
            if (n == 't')
            {
                o += '\t';
                ++i;
                continue;
            }
            if (n == 'r')
            {
                o += '\r';
                ++i;
                continue;
            }
            if (n == 'n')
            {
                o += '\n';
                ++i;
                continue;
            }
        }
        o += v[i];
    }
    return o;
}

bool tsv_parse(std::string_view text, std::vector<TsvRow> &rows, std::string *err)
{
    rows.clear();
    size_t pos = 0;
    int ln = 0;
    int kcols = -1;
    std::unordered_set<std::string> paths;
    std::vector<std::string_view> c;
    std::string path;
    while (pos < text.size())
    {
        size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1;
        ++ln;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty())
            continue;
        c.clear();
        size_t b = 0;
        while (true)
        {
            size_t t = line.find('\t', b);
            c.push_back(line.substr(b, t == std::string_view::npos ? std::string_view::npos : t - b));
            if (t == std::string_view::npos)
                break;
            b = t + 1;
        }
        if (ln == 1)
        {
            if (c.size() < 3 || c[c.size() - 2] != "t" || c.back() != "v")
            {
                if (err)
                    *err = "bad header";
                return false;
            }
            kcols = (int)c.size() - 2;
            continue;
        }
        if ((int)c.size() != kcols + 2)
        {
            if (err)
                *err = "line " + std::to_string(ln) + ": " + std::to_string(c.size()) + " cells";
            return false;
        }
        TsvRow r;
        path.clear();
        for (int k = 0; k < kcols; ++k)
        {
            if (c[k].empty())
                break;
            char ty = c[k][0];
            if (ty != 's' && ty != 'i')
            {
                if (err)
                    *err = "line " + std::to_string(ln) + ": key cell type";
                return false;
            }
            r.ktype += ty;
            r.key.push_back(tsv_unescape(c[k].substr(1)));
            path.append(c[k]);
            path.push_back('\x1f');
        }
        if (c[kcols].size() != 1)
        {
            if (err)
                *err = "line " + std::to_string(ln) + ": t";
            return false;
        }
        r.t = c[kcols][0];
        r.v = tsv_unescape(c[kcols + 1]);
        if (!paths.insert(path).second)
        {
            if (err)
                *err = "line " + std::to_string(ln) + ": duplicate path";
            return false;
        }
        rows.push_back(std::move(r));
    }
    if (kcols < 0)
    {
        if (err)
            *err = "empty";
        return false;
    }
    return true;
}

static HMODULE self_module()
{
    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&self_module), &h);
    return h;
}
static std::wstring res_name(std::string_view name)
{
    std::wstring w;
    for (char c : name)
    {
        char u = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
        if (!((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')))
            u = '_';
        w += (wchar_t)u;
    }
    return w;
}

bool data_res(std::string_view name, std::string &out)
{
    HMODULE m = self_module();
    if (!m)
        return false;
    std::wstring n = res_name(name);
    HRSRC r = FindResourceW(m, n.c_str(), MAKEINTRESOURCEW(10));
    if (!r)
        return false;
    HGLOBAL g = LoadResource(m, r);
    DWORD sz = SizeofResource(m, r);
    const void *p = g ? LockResource(g) : nullptr;
    if (!p)
        return false;
    out.assign(static_cast<const char *>(p), sz);
    return true;
}

static BOOL CALLBACK enum_names(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR lp)
{
    if (!IS_INTRESOURCE(name))
        reinterpret_cast<std::vector<std::string> *>(lp)->push_back(w2u(name));
    return TRUE;
}
std::vector<std::string> data_res_names()
{
    std::vector<std::string> v;
    if (HMODULE m = self_module())
        EnumResourceNamesW(m, MAKEINTRESOURCEW(10), enum_names, reinterpret_cast<LONG_PTR>(&v));
    return v;
}

namespace
{
struct PakNolaOverlay
{
    std::string mod_name;
    std::string file_low;
    std::string text;
};

struct OverlaySnap
{
    std::string pak_sig;
    bool nola_pak_found = false;
    bool legacy_npccopy_pak = false;
    overlay::PakMeta nola_meta;
    bool mod_pak_found = false;
    overlay::ModPakMeta mod_meta;
    bool pack_hit = false;
    std::wstring pack_dir;
    std::string pack_manifest_quest_sha16;
    std::vector<PakNolaOverlay> pak_overlays;
    std::vector<overlay::DetCfgOv> det_cfgs;
    std::vector<std::pair<std::string, std::wstring>> mod_dirs;
};

struct OverlayState
{
    std::mutex mu;
    bool init = false;
    bool test_override = false;
    std::wstring test_mod_dir;
    std::wstring test_mods_pak_dir;
    OverlaySnap snap;
};

OverlayState &ov_state()
{
    static OverlayState s;
    return s;
}

std::wstring self_module_path()
{
    HMODULE m = self_module();
    if (!m)
        return {};
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(m, buf, (DWORD)(sizeof buf / sizeof buf[0]));
    return n ? std::wstring(buf, n) : std::wstring();
}

std::wstring strip_trailing_seps(std::wstring p)
{
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/'))
        p.pop_back();
    return p;
}

std::wstring detect_mod_dir(const std::wstring &mod_file)
{
    size_t sl = mod_file.find_last_of(L"\\/");
    if (sl == std::wstring::npos)
        return {};
    std::wstring dir = strip_trailing_seps(mod_file.substr(0, sl));
    size_t sl2 = dir.find_last_of(L"\\/");
    if (sl2 != std::wstring::npos)
    {
        std::wstring leaf = dir.substr(sl2 + 1);
        if (_wcsicmp(leaf.c_str(), L"dlls") == 0)
            dir = strip_trailing_seps(dir.substr(0, sl2));
    }
    return dir;
}

std::wstring detect_mods_pak_dir(const std::wstring &mod_file)
{
    std::wstring p = mod_file;
    for (int i = 0; i < 10; ++i)
    {
        size_t k = p.find_last_of(L"\\/");
        if (k == std::wstring::npos)
            break;
        p.resize(k);
        std::wstring cand = p + L"\\Content\\Paks\\~mods";
        if (dir_ok(cand))
            return cand;
    }
    return {};
}

struct ScannedPak
{
    overlay::PakEntry entry;
    std::wstring full_path;
};

constexpr uint64_t kPakFullHashLimit = 16ull * 1024ull * 1024ull;
constexpr uint64_t kPakSampleBytes = 64ull * 1024ull;
constexpr size_t kMaxPakNolaEntryBytes = 4u * 1024u * 1024ull;
constexpr size_t kMaxPakMetaBytes = 64u * 1024u * 1024u;

struct UniqueFileHandle
{
    HANDLE h = INVALID_HANDLE_VALUE;
    ~UniqueFileHandle()
    {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};

bool read_file_slice(HANDLE fh, uint64_t off, void *dst, size_t len)
{
    if (len == 0)
        return true;
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(off);
    if (!SetFilePointerEx(fh, li, nullptr, FILE_BEGIN))
        return false;
    auto *p = static_cast<uint8_t *>(dst);
    size_t got = 0;
    while (got < len)
    {
        DWORD want = static_cast<DWORD>(std::min<size_t>(len - got, 1024u * 1024u));
        DWORD nread = 0;
        if (!ReadFile(fh, p + got, want, &nread, nullptr) || nread == 0)
            return false;
        got += nread;
    }
    return true;
}

bool hash_file_span(HANDLE fh, uint64_t off, uint64_t len, ::nola::hash::Xxh64 &h)
{
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(off);
    if (!SetFilePointerEx(fh, li, nullptr, FILE_BEGIN))
        return false;
    std::vector<uint8_t> buf(static_cast<size_t>(std::min<uint64_t>(len, kPakSampleBytes)));
    uint64_t rem = len;
    while (rem > 0)
    {
        DWORD want = static_cast<DWORD>(std::min<uint64_t>(rem, buf.size()));
        DWORD nread = 0;
        if (!ReadFile(fh, buf.data(), want, &nread, nullptr) || nread == 0)
            return false;
        h.update(buf.data(), nread);
        rem -= nread;
    }
    return true;
}

uint64_t compute_pak_content_xxh64(const std::wstring &path, uint64_t sz)
{
    if (sz == 0)
        return ::nola::hash::xxh64(nullptr, 0, 0);
    UniqueFileHandle f{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (f.h == INVALID_HANDLE_VALUE)
        return 0;
    ::nola::hash::Xxh64 h(0);
    bool ok = false;
    if (sz <= kPakFullHashLimit)
    {
        ok = hash_file_span(f.h, 0, sz, h);
    }
    else
    {
        const uint64_t mid = (sz / 2) - (kPakSampleBytes / 2);
        const uint64_t tail = sz - kPakSampleBytes;
        ok = hash_file_span(f.h, 0, kPakSampleBytes, h) && hash_file_span(f.h, mid, kPakSampleBytes, h) &&
             hash_file_span(f.h, tail, kPakSampleBytes, h);
    }
    return ok ? h.digest() : 0;
}

struct BufR
{
    const uint8_t *p = nullptr;
    size_t n = 0;
    size_t pos = 0;

    bool has(size_t k) const
    {
        return pos <= n && k <= n - pos;
    }
    bool skip(size_t k)
    {
        if (!has(k))
            return false;
        pos += k;
        return true;
    }
    bool u8(uint8_t &v)
    {
        if (!has(1))
            return false;
        v = p[pos++];
        return true;
    }
    bool u32(uint32_t &v)
    {
        if (!has(4))
            return false;
        std::memcpy(&v, p + pos, 4);
        pos += 4;
        return true;
    }
    bool i32(int32_t &v)
    {
        if (!has(4))
            return false;
        std::memcpy(&v, p + pos, 4);
        pos += 4;
        return true;
    }
    bool u64(uint64_t &v)
    {
        if (!has(8))
            return false;
        std::memcpy(&v, p + pos, 8);
        pos += 8;
        return true;
    }
    bool i64(int64_t &v)
    {
        if (!has(8))
            return false;
        std::memcpy(&v, p + pos, 8);
        pos += 8;
        return true;
    }
    bool fstring(std::string &out)
    {
        out.clear();
        int32_t len = 0;
        if (!i32(len))
            return false;
        if (len == 0)
            return true;
        if (len > 0)
        {
            const size_t nbytes = static_cast<size_t>(len);
            if (nbytes > 1024u * 1024u || !has(nbytes))
                return false;
            size_t copy_n = (p[pos + nbytes - 1] == 0) ? (nbytes - 1) : nbytes;
            out.assign(reinterpret_cast<const char *>(p + pos), copy_n);
            pos += nbytes;
            return true;
        }
        const int64_t wcount64 = -static_cast<int64_t>(len);
        if (wcount64 <= 0 || wcount64 > 512LL * 1024)
            return false;
        const size_t wcount = static_cast<size_t>(wcount64);
        if (!has(wcount * 2))
            return false;
        std::wstring ws(wcount, L'\0');
        std::memcpy(ws.data(), p + pos, wcount * 2);
        pos += wcount * 2;
        while (!ws.empty() && ws.back() == L'\0')
            ws.pop_back();
        out = w2u(ws);
        return true;
    }
};

struct PakInfoParsed
{
    uint32_t version = 0;
    uint64_t index_off = 0;
    uint64_t index_size = 0;
    uint64_t footer_off = 0;
    bool method_u8 = false;
    std::vector<std::string> comp_methods;
};

bool parse_pak_info(HANDLE fh, uint64_t fsize, PakInfoParsed &out)
{
    if (fsize < 44)
        return false;
    const size_t tail_sz = static_cast<size_t>(std::min<uint64_t>(fsize, 256));
    std::vector<uint8_t> tail(tail_sz);
    if (!read_file_slice(fh, fsize - tail_sz, tail.data(), tail_sz))
        return false;

    struct Spec
    {
        uint64_t total_size;
        bool has_guid;
        bool has_enc;
        uint64_t frozen_bytes;
        int comp_slots;
        uint32_t min_ver;
        uint32_t max_ver;
    };
    static constexpr Spec kSpecs[] = {
        {221, true, true, 0, 5, 8, 11}, {189, true, true, 0, 4, 8, 8}, {222, true, true, 1, 5, 9, 9},
        {190, true, true, 1, 4, 9, 9},  {61, true, true, 0, 0, 7, 7},  {45, false, true, 0, 0, 4, 6},
        {44, false, false, 0, 0, 3, 3},
    };

    for (const auto &sp : kSpecs)
    {
        if (fsize < sp.total_size)
            continue;
        BufR r{tail.data(), tail.size(), tail.size() - static_cast<size_t>(sp.total_size)};
        if (sp.has_guid && !r.skip(16))
            continue;
        uint8_t enc_idx = 0;
        if (sp.has_enc && !r.u8(enc_idx))
            continue;
        uint32_t magic = 0, ver = 0;
        int64_t ioff = 0, isz = 0;
        if (!r.u32(magic) || magic != 0x5A6F12E1u)
            continue;
        if (!r.u32(ver) || ver < sp.min_ver || ver > sp.max_ver)
            continue;
        if (!r.i64(ioff) || !r.i64(isz))
            continue;
        if (!r.skip(20 + static_cast<size_t>(sp.frozen_bytes)))
            continue;
        if (enc_idx != 0)
            return false;
        if (ioff < 0 || isz <= 0 || static_cast<uint64_t>(isz) > kMaxPakMetaBytes)
            continue;
        const uint64_t data_end = fsize - sp.total_size;
        if (static_cast<uint64_t>(ioff) > data_end ||
            static_cast<uint64_t>(isz) > data_end - static_cast<uint64_t>(ioff))
            continue;

        out.version = ver;
        out.index_off = static_cast<uint64_t>(ioff);
        out.index_size = static_cast<uint64_t>(isz);
        out.footer_off = data_end;
        out.method_u8 = (ver == 8 && sp.comp_slots == 4);
        out.comp_methods.clear();
        for (int s = 0; s < sp.comp_slots; ++s)
        {
            if (!r.has(32))
                return false;
            const char *cp = reinterpret_cast<const char *>(r.p + r.pos);
            size_t len = 0;
            while (len < 32 && cp[len] != '\0')
                ++len;
            out.comp_methods.push_back(overlay::ascii_lower(std::string_view(cp, len)));
            r.skip(32);
        }
        return true;
    }
    return false;
}

std::string pak_method_name(const PakInfoParsed &info, uint32_t method_idx)
{
    if (method_idx == 0)
        return {};
    if (info.version < 8)
    {
        if (method_idx == 1)
            return "zlib";
        if (method_idx == 2)
            return "gzip";
        return "custom";
    }
    if (method_idx - 1 < info.comp_methods.size())
        return info.comp_methods[method_idx - 1];
    return {};
}

bool decompress_pak_blocks(HANDLE fh, uint64_t data_limit, uint64_t block_base_off,
                           const std::vector<std::pair<int64_t, int64_t>> &blocks, uint64_t uncomp_sz, uint32_t blk_sz,
                           const std::string &method_low, std::string &out_text)
{
    if (uncomp_sz == 0 || uncomp_sz > kMaxPakNolaEntryBytes || blocks.empty())
        return false;
    out_text.assign(static_cast<size_t>(uncomp_sz), '\0');
    uint64_t rem = uncomp_sz;
    size_t out_pos = 0;
    std::vector<uint8_t> comp_buf;
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        const int64_t bstart = blocks[i].first;
        const int64_t bend = blocks[i].second;
        if (bstart < 0 || bend <= bstart)
            return false;
        const uint64_t abs_s = block_base_off + static_cast<uint64_t>(bstart);
        const uint64_t abs_e = block_base_off + static_cast<uint64_t>(bend);
        if (abs_s > data_limit || abs_e > data_limit || abs_e < abs_s)
            return false;
        const uint64_t clen = abs_e - abs_s;
        if (clen == 0 || clen > kMaxPakNolaEntryBytes + 4096)
            return false;
        const uint64_t raw_u64 = (blocks.size() == 1 || blk_sz == 0) ? rem : std::min<uint64_t>(blk_sz, rem);
        if (raw_u64 == 0 || out_pos + raw_u64 > uncomp_sz)
            return false;
        const size_t raw_chunk = static_cast<size_t>(raw_u64);
        comp_buf.resize(static_cast<size_t>(clen));
        if (!read_file_slice(fh, abs_s, comp_buf.data(), comp_buf.size()))
            return false;

        if (method_low == "zlib")
        {
            if (!::nola::zlib::decompress_block(comp_buf.data(), comp_buf.size(), out_text.data() + out_pos, raw_chunk))
                return false;
        }
        else if (method_low == "oodle")
        {
            OodleDecFn dec = g_oodleDec.load(std::memory_order_acquire);
            if (!dec || !dec(comp_buf.data(), comp_buf.size(), out_text.data() + out_pos, raw_chunk))
                return false;
        }
        else
        {
            return false;
        }
        out_pos += raw_chunk;
        rem -= raw_u64;
    }
    return rem == 0 && out_pos == static_cast<size_t>(uncomp_sz);
}

bool read_pak_entry_payload(HANDLE fh, const PakInfoParsed &info, uint64_t entry_off, uint64_t uncomp_sz,
                            uint32_t method_idx, const std::vector<std::pair<int64_t, int64_t>> *opt_blocks,
                            uint32_t opt_blk_sz, std::string &out_text)
{
    if (uncomp_sz == 0 || uncomp_sz > kMaxPakNolaEntryBytes || entry_off >= info.index_off)
        return false;
    if (method_idx == 0)
    {
        const uint64_t hdr_sz = info.method_u8 ? 50ull : 53ull;
        if (hdr_sz > info.index_off - entry_off)
            return false;
        const uint64_t payload_off = entry_off + hdr_sz;
        if (uncomp_sz > info.index_off - payload_off)
            return false;
        out_text.assign(static_cast<size_t>(uncomp_sz), '\0');
        return read_file_slice(fh, payload_off, out_text.data(), static_cast<size_t>(uncomp_sz));
    }

    const std::string method_low = pak_method_name(info, method_idx);
    if (method_low != "zlib" && method_low != "oodle")
        return false;

    if (opt_blocks)
    {
        const uint64_t base_off = (info.version >= 5) ? entry_off : 0ull;
        return decompress_pak_blocks(fh, info.index_off, base_off, *opt_blocks, uncomp_sz, opt_blk_sz, method_low,
                                     out_text);
    }

    // V10/V11: read exact inline FPakEntry compression blocks from entry_off + 48.
    uint8_t fixed_hdr[52]{};
    if (52ull > info.index_off - entry_off || !read_file_slice(fh, entry_off, fixed_hdr, sizeof(fixed_hdr)))
        return false;
    uint32_t inline_nblocks = 0;
    std::memcpy(&inline_nblocks, fixed_hdr + 48, 4);
    if (inline_nblocks == 0 || inline_nblocks > 1024)
        return false;
    const size_t blk_bytes = static_cast<size_t>(inline_nblocks) * 16u + 5u;
    if (52ull + blk_bytes > info.index_off - entry_off)
        return false;
    std::vector<uint8_t> blk_raw(blk_bytes);
    if (!read_file_slice(fh, entry_off + 52ull, blk_raw.data(), blk_bytes))
        return false;
    BufR br{blk_raw.data(), blk_raw.size(), 0};
    std::vector<std::pair<int64_t, int64_t>> blocks(inline_nblocks);
    for (uint32_t i = 0; i < inline_nblocks; ++i)
    {
        if (!br.i64(blocks[i].first) || !br.i64(blocks[i].second))
            return false;
    }
    uint8_t inline_flags = 0;
    uint32_t inline_blk_sz = 0;
    if (!br.u8(inline_flags) || !br.u32(inline_blk_sz))
        return false;
    if ((inline_flags & 3u) != 0)
        return false;
    return decompress_pak_blocks(fh, info.index_off, entry_off, blocks, uncomp_sz, inline_blk_sz, method_low, out_text);
}

void extract_pak_nola_files(const std::wstring &pak_path, std::vector<PakNolaOverlay> &out,
                            std::string *meta_out = nullptr, std::vector<overlay::DetCfgOv> *det_out = nullptr,
                            std::string *mod_meta_out = nullptr)
{
    UniqueFileHandle f{CreateFileW(pak_path.c_str(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (f.h == INVALID_HANDLE_VALUE)
        return;
    LARGE_INTEGER fsz_li{};
    if (!GetFileSizeEx(f.h, &fsz_li) || fsz_li.QuadPart < 44)
        return;
    const uint64_t fsize = static_cast<uint64_t>(fsz_li.QuadPart);

    PakInfoParsed info;
    if (!parse_pak_info(f.h, fsize, info))
        return;

    std::vector<uint8_t> idx(static_cast<size_t>(info.index_size));
    if (!read_file_slice(f.h, info.index_off, idx.data(), idx.size()))
        return;

    BufR ir{idx.data(), idx.size(), 0};
    std::string mount_point;
    int32_t record_count = 0;
    if (!ir.fstring(mount_point) || !ir.i32(record_count) || record_count < 0)
        return;

    struct PendingItem
    {
        std::string mod_name;
        std::string file_low;
        std::string text;
    };
    std::vector<PendingItem> found;

    if (info.version >= 10)
    {
        if (!ir.skip(8)) // PathHashSeed
            return;
        int32_t has_phi = 0;
        if (!ir.i32(has_phi))
            return;
        if (has_phi && !ir.skip(16 + 20))
            return;
        int32_t has_pdi = 0;
        int64_t pdi_off = 0, pdi_sz = 0;
        if (!ir.i32(has_pdi) || !has_pdi || !ir.i64(pdi_off) || !ir.i64(pdi_sz) || !ir.skip(20))
            return;
        if (pdi_off < 0 || pdi_sz <= 0 || static_cast<uint64_t>(pdi_sz) > kMaxPakMetaBytes ||
            static_cast<uint64_t>(pdi_off) > info.footer_off ||
            static_cast<uint64_t>(pdi_sz) > info.footer_off - static_cast<uint64_t>(pdi_off))
            return;
        int32_t enc_sz = 0;
        if (!ir.i32(enc_sz) || enc_sz < 0 || !ir.has(static_cast<size_t>(enc_sz)))
            return;
        const uint8_t *enc_ptr = ir.p + ir.pos;
        const size_t enc_len = static_cast<size_t>(enc_sz);

        std::vector<uint8_t> pdi(static_cast<size_t>(pdi_sz));
        if (!read_file_slice(f.h, static_cast<uint64_t>(pdi_off), pdi.data(), pdi.size()))
            return;
        BufR pr{pdi.data(), pdi.size(), 0};
        int32_t num_dirs = 0;
        if (!pr.i32(num_dirs) || num_dirs < 0)
            return;
        for (int32_t d = 0; d < num_dirs; ++d)
        {
            std::string dir_name;
            int32_t num_files = 0;
            if (!pr.fstring(dir_name) || !pr.i32(num_files) || num_files < 0)
                return;
            for (int32_t fi = 0; fi < num_files; ++fi)
            {
                std::string fname;
                int32_t enc_off = 0;
                if (!pr.fstring(fname) || !pr.i32(enc_off))
                    return;
                std::string full_entry = dir_name;
                if (!full_entry.empty() && full_entry.back() != '/' && full_entry.back() != '\\')
                    full_entry.push_back('/');
                full_entry += fname;
                const bool meta_entry = overlay::is_nola_pak_meta_path(full_entry);
                const bool mod_meta_entry = mod_meta_out != nullptr && overlay::is_nola_mod_pak_meta_path(full_entry);
                const bool det_cfg = (det_out != nullptr) && overlay::is_item_proto_cfg_path(full_entry);
                std::string mod_name, file_out;
                if (!meta_entry && !mod_meta_entry && !det_cfg &&
                    !overlay::extract_pak_nola_target(mount_point, full_entry, mod_name, file_out))
                    continue;
                if (enc_off < 0 || static_cast<size_t>(enc_off) >= enc_len)
                    continue;
                BufR er{enc_ptr, enc_len, static_cast<size_t>(enc_off)};
                uint32_t flags = 0;
                if (!er.u32(flags))
                    continue;
                const bool bOffset32 = (flags & 0x80000000u) != 0;
                const bool bUncomp32 = (flags & 0x40000000u) != 0;
                const uint32_t method_idx = (flags >> 23) & 0x3Fu;
                const bool bEncrypted = ((flags >> 22) & 1u) != 0;
                if (bEncrypted)
                    continue;
                uint64_t entry_off = 0, uncomp_sz = 0;
                if (bOffset32)
                {
                    uint32_t v = 0;
                    if (!er.u32(v))
                        continue;
                    entry_off = v;
                }
                else if (!er.u64(entry_off))
                {
                    continue;
                }
                if (bUncomp32)
                {
                    uint32_t v = 0;
                    if (!er.u32(v))
                        continue;
                    uncomp_sz = v;
                }
                else if (!er.u64(uncomp_sz))
                {
                    continue;
                }
                std::string text;
                if (read_pak_entry_payload(f.h, info, entry_off, uncomp_sz, method_idx, nullptr, 0, text))
                {
                    if (meta_entry)
                    {
                        if (meta_out)
                            *meta_out = std::move(text);
                    }
                    else if (mod_meta_entry)
                        *mod_meta_out = std::move(text);
                    else if (det_cfg)
                        overlay::det_cfg_apply(*det_out, text);
                    else
                        found.push_back({std::move(mod_name), overlay::ascii_lower(file_out), std::move(text)});
                }
            }
        }
    }
    else
    {
        for (int32_t i = 0; i < record_count; ++i)
        {
            std::string entry_path;
            int64_t entry_off = 0, comp_sz = 0, uncomp_sz = 0;
            uint32_t method_idx = 0;
            if (!ir.fstring(entry_path) || !ir.i64(entry_off) || !ir.i64(comp_sz) || !ir.i64(uncomp_sz))
                return;
            if (info.method_u8)
            {
                uint8_t m8 = 0;
                if (!ir.u8(m8))
                    return;
                method_idx = m8;
            }
            else if (!ir.u32(method_idx))
            {
                return;
            }
            (void)comp_sz;
            if (!ir.skip(20)) // Hash
                return;
            std::vector<std::pair<int64_t, int64_t>> blocks;
            if (method_idx != 0)
            {
                uint32_t nblk = 0;
                if (!ir.u32(nblk) || nblk > 65536)
                    return;
                blocks.resize(nblk);
                for (uint32_t b = 0; b < nblk; ++b)
                {
                    if (!ir.i64(blocks[b].first) || !ir.i64(blocks[b].second))
                        return;
                }
            }
            uint8_t flags = 0;
            uint32_t blk_sz = 0;
            if (!ir.u8(flags) || !ir.u32(blk_sz))
                return;
            if ((flags & 3u) != 0 || entry_off < 0 || uncomp_sz <= 0)
                continue;
            const bool meta_entry = overlay::is_nola_pak_meta_path(entry_path);
            const bool mod_meta_entry = mod_meta_out != nullptr && overlay::is_nola_mod_pak_meta_path(entry_path);
            const bool det_cfg = (det_out != nullptr) && overlay::is_item_proto_cfg_path(entry_path);
            std::string mod_name, file_out;
            if (!meta_entry && !mod_meta_entry && !det_cfg &&
                !overlay::extract_pak_nola_target(mount_point, entry_path, mod_name, file_out))
                continue;
            std::string text;
            const auto *blk_ptr = method_idx != 0 ? &blocks : nullptr;
            if (read_pak_entry_payload(f.h, info, static_cast<uint64_t>(entry_off), static_cast<uint64_t>(uncomp_sz),
                                       method_idx, blk_ptr, blk_sz, text))
            {
                if (meta_entry)
                {
                    if (meta_out)
                        *meta_out = std::move(text);
                }
                else if (mod_meta_entry)
                    *mod_meta_out = std::move(text);
                else if (det_cfg)
                    overlay::det_cfg_apply(*det_out, text);
                else
                    found.push_back({std::move(mod_name), overlay::ascii_lower(file_out), std::move(text)});
            }
        }
    }

    std::sort(found.begin(), found.end(), [](const PendingItem &a, const PendingItem &b) {
        std::string am = overlay::ascii_lower(a.mod_name);
        std::string bm = overlay::ascii_lower(b.mod_name);
        if (am != bm)
            return am < bm;
        return a.file_low < b.file_low;
    });
    for (auto &item : found)
        out.push_back({std::move(item.mod_name), std::move(item.file_low), std::move(item.text)});
}

void scan_pak_entries(const std::wstring &dir, const std::string &rel_prefix, std::vector<ScannedPak> &out, int depth)
{
    if (depth > 16 || dir.empty())
        return;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        std::wstring nm(fd.cFileName);
        if (nm == L"." || nm == L"..")
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        std::string nm_u8 = w2u(nm);
        std::string rel = rel_prefix.empty() ? nm_u8 : (rel_prefix + "/" + nm_u8);
        std::wstring full = dir + L"\\" + nm;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            scan_pak_entries(full, rel, out, depth + 1);
            continue;
        }
        if (overlay::is_pak_ext(overlay::ascii_lower(nm_u8)))
        {
            uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | static_cast<uint64_t>(fd.nFileSizeLow);
            uint64_t chash = compute_pak_content_xxh64(full, sz);
            out.push_back({{std::move(rel), sz, chash}, std::move(full)});
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

std::vector<std::pair<std::string, std::wstring>> scan_mod_data_dirs(const std::wstring &mod_data_root)
{
    std::vector<std::pair<std::string, std::wstring>> out;
    if (mod_data_root.empty() || !dir_ok(mod_data_root))
        return out;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((mod_data_root + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return out;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        std::wstring nm(fd.cFileName);
        if (nm == L"." || nm == L"..")
            continue;
        out.push_back({w2u(nm), mod_data_root + L"\\" + nm});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    return out;
}

constexpr int kExpectedNolaPakSchema = 2;

// Single source of truth for the `io.nola_pak` line (startup log + `nola status`).
std::string pak_reason(const OverlaySnap &snap)
{
    if (snap.legacy_npccopy_pak)
        return "ok=0 why=legacy_npccopy_shadow file=zzzzzzz_NolaNpcCopy_P.pak";
    if (!snap.nola_pak_found)
        return "ok=0 why=missing";
    if (snap.nola_meta.schema <= 0)
        return "ok=0 why=no_meta";
    if (snap.nola_meta.schema < kExpectedNolaPakSchema)
        return "ok=0 why=stale_schema have=" + std::to_string(snap.nola_meta.schema) +
               " want=" + std::to_string(kExpectedNolaPakSchema);
    return "ok=1 schema=" + std::to_string(snap.nola_meta.schema);
}

std::string pak_leaf_lower(const std::string &rel_low)
{
    size_t sl = rel_low.find_last_of('/');
    return sl == std::string::npos ? rel_low : rel_low.substr(sl + 1);
}

// Local startup pak sanity: zzzzzz_Nola_P.pak must be present and current, and the retired
// zzzzzzz_NolaNpcCopy_P.pak (7 z's mounts above 6 z's) must not shadow its prototypes.
// Pure state mutation: logging happens in log_nola_pak() after st.mu is released.
void check_nola_pak(const std::vector<ScannedPak> &scanned, OverlaySnap &snap)
{
    for (const auto &sp : scanned)
    {
        std::string rel_low = overlay::normalize_relpath(sp.entry.relpath);
        if (!overlay::is_nola_self_pak(rel_low))
            continue;
        std::string leaf = pak_leaf_lower(rel_low);
        if (leaf == "zzzzzz_nola_p.pak")
        {
            snap.nola_pak_found = true;
            std::vector<PakNolaOverlay> ignored;
            std::string meta;
            extract_pak_nola_files(sp.full_path, ignored, &meta);
            if (!meta.empty())
            {
                // The tolerant parse keeps partial fields (schema) on error, which the stale-schema diagnostic reads.
                auto parsed = overlay::parse_nola_pak_meta_expected(meta);
                snap.nola_meta = parsed ? std::move(*parsed) : overlay::parse_nola_pak_meta(meta);
            }
            continue;
        }
        if (leaf == "zzzzzz_nola_zmod_p.pak")
        {
            snap.mod_pak_found = true;
            std::vector<PakNolaOverlay> ignored;
            std::string mod_meta;
            extract_pak_nola_files(sp.full_path, ignored, nullptr, nullptr, &mod_meta);
            auto parsed = overlay::parse_nola_mod_pak_meta_expected(mod_meta);
            snap.mod_meta = parsed ? std::move(*parsed) : overlay::parse_nola_mod_pak_meta(mod_meta);
            continue;
        }
        if (leaf == "zzzzzzz_nolanpccopy_p.pak")
            snap.legacy_npccopy_pak = true;
    }
}

// Emits the pak. / io.nola_pak lines for an already-computed snapshot. Must be called with no
// lock held: x0::logf() may take locks of its own.
void log_nola_pak(const OverlaySnap &snap)
{
    if (snap.legacy_npccopy_pak)
        x0::logf(LogLevel::Warn, "pak.shadow_legacy file=zzzzzzz_NolaNpcCopy_P.pak action=delete");
    if (!snap.nola_pak_found)
        x0::logf(LogLevel::Error, "pak.missing file=zzzzzz_Nola_P.pak");
    else if (snap.nola_meta.schema <= 0)
        x0::logf(LogLevel::Warn, "pak.meta ok=0 why=missing_or_unreadable");
    else
    {
        x0::logf("pak.meta schema=%d s2p_folded=%d loot_body_proto=%d nodes=%lld files=%lld static_sha16=%s",
                 snap.nola_meta.schema, snap.nola_meta.s2p_folded ? 1 : 0, snap.nola_meta.loot_body_proto ? 1 : 0,
                 snap.nola_meta.node_count, snap.nola_meta.file_count, snap.nola_meta.static_sha16.c_str());
        if (snap.nola_meta.schema < kExpectedNolaPakSchema)
            x0::logf(LogLevel::Warn, "pak.outdated have=%d want=%d", snap.nola_meta.schema, kExpectedNolaPakSchema);
    }
    if (snap.mod_pak_found)
    {
        const char *why = overlay::mod_pak_stale_why(snap.mod_meta, snap.pak_sig, kExpectedNolaPakSchema,
                                                     snap.pack_manifest_quest_sha16);
        if (*why == '\0')
            x0::logf("io.nola_mod_pak ok=1 schema=%d pak_sig=%s nodes=%lld factions=%lld sha16=%s",
                     snap.mod_meta.schema, snap.pak_sig.c_str(), snap.mod_meta.delta_nodes,
                     snap.mod_meta.delta_factions, snap.mod_meta.quest_input_sha16.c_str());
        else
            x0::logf(LogLevel::Warn, "io.nola_mod_pak ok=0 why=%s have_sig=%s want_sig=%s schema=%d", why,
                     snap.mod_meta.pak_sig.empty() ? "none" : snap.mod_meta.pak_sig.c_str(),
                     snap.pak_sig.empty() ? "none" : snap.pak_sig.c_str(), snap.mod_meta.schema);
    }
    x0::logf("io.nola_pak %s", pak_reason(snap).c_str());
}

OverlaySnap overlay_snapshot()
{
    auto &st = ov_state();
    OverlaySnap snap;
    bool do_log = false;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.init)
        {
            std::wstring mod_dir;
            std::wstring mods_pak_dir;
            if (st.test_override)
            {
                mod_dir = strip_trailing_seps(st.test_mod_dir);
                mods_pak_dir = strip_trailing_seps(st.test_mods_pak_dir);
            }
            else
            {
                std::wstring mf = self_module_path();
                mod_dir = detect_mod_dir(mf);
                mods_pak_dir = detect_mods_pak_dir(mf);
            }
            std::vector<ScannedPak> scanned;
            if (!mods_pak_dir.empty() && dir_ok(mods_pak_dir))
                scan_pak_entries(mods_pak_dir, {}, scanned, 0);
            std::vector<overlay::PakEntry> paks;
            paks.reserve(scanned.size());
            for (const auto &sp : scanned)
                paks.push_back(sp.entry);
            OverlaySnap s;
            s.pak_sig = overlay::compute_pak_sig(paks);
            std::sort(scanned.begin(), scanned.end(), [](const ScannedPak &a, const ScannedPak &b) {
                return overlay::pak_mount_less(a.entry.relpath, b.entry.relpath);
            });
            for (const auto &sp : scanned)
            {
                std::string rel_low = overlay::normalize_relpath(sp.entry.relpath);
                if (!overlay::is_pak_ext(rel_low) || overlay::is_nola_self_pak(rel_low))
                    continue;
                // `scanned` is already in mount order, so accumulating here gives the same
                // last-write-wins precedence the game's pak loader applies.
                extract_pak_nola_files(sp.full_path, s.pak_overlays, nullptr, &s.det_cfgs);
            }
            check_nola_pak(scanned, s);
            if (!mod_dir.empty() && s.pak_sig != "vanilla")
            {
                std::wstring pd = mod_dir + L"\\pack_data\\" + u2w(s.pak_sig);
                if (dir_ok(pd))
                {
                    s.pack_hit = true;
                    s.pack_dir = std::move(pd);
                }
            }
            if (s.pack_hit && s.mod_pak_found)
            {
                std::string manifest_txt;
                if (in::read_all(s.pack_dir + L"\\pack_manifest.txt", manifest_txt))
                    s.pack_manifest_quest_sha16 = overlay::parse_pack_manifest_quest_sha16(manifest_txt);
            }
            if (!mod_dir.empty())
                s.mod_dirs = scan_mod_data_dirs(mod_dir + L"\\mod_data");
            st.snap = std::move(s);
            st.init = true;
            do_log = true;
        }
        snap = st.snap;
    }
    if (do_log)
    {
        log_nola_pak(snap);
        x0::logf("io.overlay pak_sig=%s pack_hit=%d pak_nola=%zu mods=%zu", snap.pak_sig.c_str(), snap.pack_hit ? 1 : 0,
                 snap.pak_overlays.size(), snap.mod_dirs.size());
    }
    return snap;
}
} // namespace

void set_overlay_dirs_for_test(const std::wstring &mod_dir, const std::wstring &mods_pak_dir)
{
    auto &st = ov_state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.test_override = true;
    st.test_mod_dir = mod_dir;
    st.test_mods_pak_dir = mods_pak_dir;
    st.init = false;
    st.snap = {};
}

void reset_overlay_for_test()
{
    auto &st = ov_state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.test_override = false;
    st.test_mod_dir.clear();
    st.test_mods_pak_dir.clear();
    st.init = false;
    st.snap = {};
}

std::string overlay_pak_sig()
{
    return overlay_snapshot().pak_sig;
}

std::vector<overlay::DetCfgOv> detector_cfg_overrides()
{
    return overlay_snapshot().det_cfgs;
}

int nola_pak_schema()
{
    return overlay_snapshot().nola_meta.schema;
}

std::string nola_pak_status()
{
    return pak_reason(overlay_snapshot());
}
} // namespace x0::in

namespace x0
{
double now()
{
    return ::nola::diag::now();
}
int64_t wall_ms()
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000ULL);
}
const std::string &role()
{
    in::role_init();
    const std::string *p = in::rs().cur.load();
    return p ? *p : in::rs().role;
}
const std::string &boot_role()
{
    in::role_init();
    return in::rs().role;
}
bool set_session_role(std::string_view r, std::string_view why)
{
    in::role_init();
    auto &s = in::rs();
    const std::string *want = r == "host" ? &in::kRoleHost : r == "client" ? &in::kRoleClient : &s.role;
    const std::string *was = s.cur.load();
    if (!was)
        was = &s.role;
    if (*was == *want)
    {
        s.cur = want;
        return false;
    }
    s.cur = want;
    auto lf_q = [](std::string_view sv) {
        if (sv.empty())
            return std::string("\"\"");
        bool need = false;
        for (unsigned char c : sv)
            if (c <= ' ' || c == '"' || c == '\\')
            {
                need = true;
                break;
            }
        if (!need)
            return std::string(sv);
        std::string o;
        o.reserve(sv.size() + 2);
        o.push_back('"');
        for (unsigned char c : sv)
        {
            if (c == '"' || c == '\\')
            {
                o.push_back('\\');
                o.push_back((char)c);
            }
            else if (c == '\n')
                o += "\\n";
            else if (c == '\r')
                o += "\\r";
            else if (c == '\t')
                o += "\\t";
            else
                o.push_back((char)c);
        }
        o.push_back('"');
        return o;
    };
    logf("role.switch from=%s to=%s why=%s boot=%s", was->c_str(), want->c_str(), lf_q(why).c_str(), s.role.c_str());
    std::string a = *was, b = *want;
    for (auto &[m, cb] : in::role_cbs())
    {
        if (m != Mod::x0 && !port(m))
            continue;
        try
        {
            cb(a, b);
        }
        catch (...)
        {
            logf(LogLevel::Error, "role.cb_err mod=%s err=exception", mod_name(m));
        }
    }
    return true;
}
void on_role(Mod m, RoleCb cb)
{
    in::role_cbs().push_back({m, std::move(cb)});
}
bool is_host()
{
    return role() == "host";
}
bool is_client()
{
    return role() == "client";
}
const std::wstring &bridge_dir()
{
    in::role_init();
    return in::rs().dir;
}
std::wstring bridge_file(std::wstring_view name)
{
    return bridge_dir() + std::wstring(name);
}

namespace
{
std::atomic<uint8_t> g_minLogLevel{static_cast<uint8_t>(LogLevel::Info)};

bool should_format(LogLevel lvl)
{
    return log_enabled(lvl) || (lvl >= LogLevel::Info && fr::active());
}

const char *lvl_prefix(LogLevel lvl)
{
    switch (lvl)
    {
    case LogLevel::Debug:
        return "[DBG] ";
    case LogLevel::Warn:
        return "[WARN] ";
    case LogLevel::Error:
        return "[ERR] ";
    default:
        return "";
    }
}

void emit_line(LogLevel lvl, std::string_view text, bool bypass_filter)
{
    if (lvl >= LogLevel::Info || bypass_filter || log_enabled(LogLevel::Debug))
        S2FR(fr::on_log(text, static_cast<uint8_t>(lvl)));
    if (!bypass_filter && !log_enabled(lvl))
        return;
    std::string line = "[NOLA:" + role() + "] " + lvl_prefix(lvl) + std::string(text);
    static std::mutex g_logMu;
    std::lock_guard<std::mutex> lk(g_logMu);
    auto &s = in::log_sink();
    if (s.out_lvl)
        s.out_lvl(lvl, line);
    else if (s.out)
        s.out(line);
    else
    {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
    }
}

void vlogf_to(LogLevel lvl, std::string_view every_key, double every_secs, const char *fmt, va_list a)
{
    char b[2048];
    va_list a2;
    va_copy(a2, a);
    int n = std::vsnprintf(b, sizeof b, fmt, a);
    if (n < 0)
    {
        va_end(a2);
        return;
    }
    std::string_view view;
    std::string dyn;
    if ((size_t)n < sizeof b)
    {
        va_end(a2);
        view = std::string_view(b, (size_t)n);
    }
    else
    {
        dyn.resize((size_t)n + 1);
        int n2 = std::vsnprintf(dyn.data(), dyn.size(), fmt, a2);
        va_end(a2);
        if (n2 < 0)
            return;
        view = std::string_view(dyn.data(), (size_t)std::min<int>(n2, (int)dyn.size() - 1));
    }
    if (every_key.empty())
        emit_line(lvl, view, false);
    else
        log_every(lvl, every_key, every_secs, view);
}
} // namespace

namespace in
{
void log_direct(LogLevel lvl, std::string_view text)
{
    emit_line(lvl, text, true);
}
} // namespace in

LogLevel log_level()
{
    return static_cast<LogLevel>(g_minLogLevel.load(std::memory_order_relaxed));
}
void set_log_level(LogLevel lvl)
{
    g_minLogLevel.store(static_cast<uint8_t>(lvl), std::memory_order_relaxed);
}
bool log_enabled(LogLevel lvl)
{
    return static_cast<uint8_t>(lvl) >= g_minLogLevel.load(std::memory_order_relaxed);
}

void log(LogLevel lvl, std::string_view text)
{
    emit_line(lvl, text, false);
}
void log(std::string_view text)
{
    emit_line(LogLevel::Info, text, false);
}
void logf(LogLevel lvl, _Printf_format_string_ const char *fmt, ...)
{
    if (!should_format(lvl))
        return;
    va_list a;
    va_start(a, fmt);
    vlogf_to(lvl, {}, 0.0, fmt, a);
    va_end(a);
}
void logf(_Printf_format_string_ const char *fmt, ...)
{
    if (!should_format(LogLevel::Info))
        return;
    va_list a;
    va_start(a, fmt);
    vlogf_to(LogLevel::Info, {}, 0.0, fmt, a);
    va_end(a);
}
void log_every(LogLevel lvl, std::string_view key, double secs, std::string_view text)
{
    if (!should_format(lvl))
        return;
    static std::mutex g_everyMu;
    static nola::StrMap<std::pair<double, int>> m;
    int dropped = 0;
    {
        std::lock_guard<std::mutex> lk(g_everyMu);
        auto it = m.find(key);
        if (it == m.end())
            it = m.emplace(std::string(key), std::pair<double, int>{0.0, 0}).first;
        auto &e = it->second;
        double t = now();
        if (e.first != 0 && t - e.first < secs)
        {
            ++e.second;
            return;
        }
        dropped = e.second;
        e.first = t == 0 ? 1e-9 : t;
        e.second = 0;
    }
    if (dropped > 0)
        emit_line(lvl, std::string(text) + " suppressed=" + std::to_string(dropped), false);
    else
        emit_line(lvl, text, false);
}
void log_every(std::string_view key, double secs, std::string_view text)
{
    log_every(LogLevel::Info, key, secs, text);
}
void log_everyf(LogLevel lvl, std::string_view key, double secs, _Printf_format_string_ const char *fmt, ...)
{
    if (!should_format(lvl))
        return;
    va_list a;
    va_start(a, fmt);
    vlogf_to(lvl, key, secs, fmt, a);
    va_end(a);
}
bool log_n(LogLevel lvl, int &counter, int max, std::string_view text)
{
    if (!should_format(lvl))
        return false;
    if (++counter > max)
        return false;
    emit_line(lvl, text, false);
    return true;
}
bool log_n(int &counter, int max, std::string_view text)
{
    return log_n(LogLevel::Info, counter, max, text);
}

bool read_bin(const std::wstring &path, std::string &out)
{
    return in::read_all(path, out);
}
bool read_text(const std::wstring &path, std::string &out)
{
    std::string raw;
    if (!in::read_all(path, raw))
        return false;
    out.clear();
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i)
    {
        if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n')
            continue;
        if (raw[i] == 0x1A)
            break;
        out += raw[i];
    }
    return true;
}
bool write_bin(const std::wstring &path, std::string_view bytes, bool atomic)
{
    if (atomic)
        return in::write_atomic(path, bytes);
    return in::write_raw(path, bytes, CREATE_ALWAYS, false);
}
bool write_text(const std::wstring &path, std::string_view text, bool atomic)
{
    return write_bin(path, in::to_crlf(text), atomic);
}
bool append_text(const std::wstring &path, std::string_view text)
{
    return in::write_raw(path, in::to_crlf(text), OPEN_ALWAYS, true);
}
bool file_exists(const std::wstring &path)
{
    return in::file_ok(path);
}
bool remove_file(const std::wstring &path)
{
    return DeleteFileW(path.c_str()) != 0;
}
int last_io_error()
{
    return in::tl_io_error;
}
std::vector<std::string> split(std::string_view s, char sep, bool keep_empty)
{
    std::vector<std::string> v;
    size_t b = 0;
    while (true)
    {
        size_t e = s.find(sep, b);
        std::string_view p = s.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b);
        if (keep_empty || !p.empty())
            v.emplace_back(p);
        if (e == std::string_view::npos)
            break;
        b = e + 1;
    }
    return v;
}

bool tsv_d1_text(std::string_view text, std::vector<TsvRow> &rows, std::string *err)
{
    return in::tsv_parse(text, rows, err);
}
bool tsv_d1(const std::wstring &path, std::vector<TsvRow> &rows, std::string *err)
{
    std::string t;
    if (!in::read_all(path, t))
    {
        if (err)
            *err = "cannot read";
        return false;
    }
    return in::tsv_parse(t, rows, err);
}
bool tsv_plain(const std::wstring &path, std::vector<std::vector<std::string>> &rows, bool skip_header)
{
    std::string t;
    if (!read_text(path, t))
        return false;
    rows.clear();
    bool first = true;
    for (auto &l : split(t, '\n', false))
    {
        if (first && skip_header)
        {
            first = false;
            continue;
        }
        first = false;
        rows.push_back(split(l, '\t', true));
    }
    return true;
}

std::wstring data_file(std::wstring_view name)
{
    return bridge_dir() + L"s2x_data\\" + std::wstring(name);
}
bool data(std::string_view name, std::string &out)
{
    // Layer 1 (dev/debug): loose bridge\s2x_data\<name>
    if (in::read_all(data_file(in::u2w(name)), out))
        return true;

    // Layer 4 (base): embedded vanilla RCDATA
    std::string cur;
    bool has = in::data_res(name, cur);

    // Deny-listed core tables NEVER accept pack_data or mod_data overlays.
    if (overlay::is_denied(name) || !overlay::is_safe_table_name(name))
    {
        if (!has)
            return false;
        out = std::move(cur);
        return true;
    }

    auto snap = in::overlay_snapshot();
    std::wstring wname = in::u2w(name);
    const std::string low_name = overlay::ascii_lower(name);

    // Layer 3a (in-pak NOLA/<Mod>/<file>, UE5 mount order)
    for (const auto &pe : snap.pak_overlays)
    {
        if (pe.file_low == low_name && !pe.text.empty())
        {
            std::string merged;
            if (overlay::apply_overlay(name, has ? std::string_view(cur) : std::string_view(), pe.text, merged))
            {
                cur = std::move(merged);
                has = true;
            }
        }
    }

    // Layer 2 (whole-modpack snapshot): <ModDir>\pack_data\<pak_sig>\<name>
    if (snap.pack_hit)
    {
        std::string pack_txt;
        if (in::read_all(snap.pack_dir + L"\\" + wname, pack_txt) && !pack_txt.empty())
        {
            cur = std::move(pack_txt);
            has = true;
        }
    }

    // Layer 3b (stackable mod-author compat patches): <ModDir>\mod_data\<ModName>\<name>
    for (const auto &md : snap.mod_dirs)
    {
        std::string patch_txt;
        if (in::read_all(md.second + L"\\" + wname, patch_txt) && !patch_txt.empty())
        {
            std::string merged;
            if (overlay::apply_overlay(name, has ? std::string_view(cur) : std::string_view(), patch_txt, merged))
            {
                cur = std::move(merged);
                has = true;
            }
        }
    }

    if (!has)
        return false;
    out = std::move(cur);
    return true;
}
bool data_tsv(std::string_view name, std::vector<TsvRow> &rows, std::string *err)
{
    std::string t;
    if (!data(name, t))
    {
        if (err)
            *err = "no data " + std::string(name);
        return false;
    }
    return in::tsv_parse(t, rows, err);
}
bool table_res(std::string_view name, std::string &out)
{
    if (fi("taball", 1) != 1 || !data(name, out))
        return false;
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return true;
}
bool table(std::string_view name, std::string &out)
{
    if (read_text(bridge_file(in::u2w(name)), out))
        return true;
    return table_res(name, out);
}
std::vector<std::string> data_names()
{
    return in::data_res_names();
}
} // namespace x0
