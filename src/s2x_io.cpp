#include "s2x_int.h"
#include "s2x_overlay_logic.h"
#include <algorithm>
#include "s2x_fr.h"
#include "nola_diag.h"
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <unordered_set>
#include <utility>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace x0
{
    namespace
    {
        struct DiagLogSink
        {
            DiagLogSink()
            {
                ::nola::diag::set_log([](const std::string& s) {
                    if (in::off_game_thread()) post([s] { in::log_direct(LogLevel::Debug, s); });
                    else in::log_direct(LogLevel::Debug, s);
                });
                ::nola::diag::set_summary_log([](const std::string& s) {
                    if (in::off_game_thread()) post([s] { in::log_direct(LogLevel::Info, s); });
                    else in::log_direct(LogLevel::Info, s);
                });
            }
        } g_diagLogSink;
    }
}

namespace x0::in
{
    std::string w2u(std::wstring_view w)
    {
        if (w.empty()) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        std::string s(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }
    std::wstring u2w(std::string_view s)
    {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
        return w;
    }

    LogSink& log_sink()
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
            std::atomic<const std::string*> cur{nullptr};
        };
        const std::string kRoleHost = "host";
        const std::string kRoleClient = "client";
        std::vector<std::pair<Mod, RoleCb>>& role_cbs()
        {
            static std::vector<std::pair<Mod, RoleCb>> v;
            return v;
        }
        RoleState& rs()
        {
            static RoleState r;
            return r;
        }
        bool file_ok(const std::wstring& p)
        {
            DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
        }
        bool dir_ok(const std::wstring& p)
        {
            DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
        }
        void ensure_dir_tree(const std::wstring& dir)
        {
            if (dir.empty()) return;
            std::wstring cur;
            cur.reserve(dir.size());
            for (size_t i = 0; i < dir.size(); ++i)
            {
                wchar_t c = dir[i];
                cur.push_back(c);
                if (c == L'\\' || c == L'/')
                {
                    if (cur.size() > 3) CreateDirectoryW(cur.c_str(), nullptr);
                }
            }
            if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/') CreateDirectoryW(cur.c_str(), nullptr);
        }
        bool skip_migrate_name(const std::wstring& name)
        {
            std::wstring low = name;
            for (auto& c : low) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
            if (low == L"in.json" || low == L"out.json" || low == L"state.json" || low == L"s2cmd.txt") return true;
            if (low.size() >= 4 && low.compare(low.size() - 4, 4, L".tmp") == 0) return true;
            if (low.size() >= 4 && low.compare(low.size() - 4, 4, L".bak") == 0) return true;
            if (low.find(L".bak-") != std::wstring::npos || low.find(L".pre-") != std::wstring::npos) return true;
            return false;
        }
        void migrate_legacy_bridge(const std::wstring& dstDir)
        {
            const std::wstring legacy = L"C:\\nola_bridge\\";
            if (_wcsicmp(dstDir.c_str(), legacy.c_str()) == 0) return;
            if (!dir_ok(L"C:\\nola_bridge")) return;
            const std::wstring marker = dstDir + L".migrated";
            if (file_ok(marker)) return;
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((legacy + L"*").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE)
            {
                do
                {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    std::wstring name(fd.cFileName);
                    if (skip_migrate_name(name)) continue;
                    CopyFileW((legacy + name).c_str(), (dstDir + name).c_str(), TRUE);
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            HANDLE mh = CreateFileW(marker.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (mh != INVALID_HANDLE_VALUE)
            {
                const char msg[] = "migrated from C:\\nola_bridge\\\n";
                DWORD wr = 0;
                WriteFile(mh, msg, (DWORD)(sizeof(msg) - 1), &wr, nullptr);
                CloseHandle(mh);
            }
        }
        std::wstring env(const wchar_t* n, bool& has)
        {
            wchar_t b[2048];
            DWORD r = GetEnvironmentVariableW(n, b, 2048);
            has = r > 0 && r < 2048;
            return has ? std::wstring(b, r) : std::wstring();
        }
        void role_init()
        {
            auto& r = rs();
            if (r.init) return;
            r.init = true;
            bool has = false;
            std::wstring e = env(L"S2_BRIDGE", has);
            if (has)
            {
                r.dir = e;
                if (!r.dir.empty() && r.dir.back() != L'\\' && r.dir.back() != L'/') r.dir.push_back(L'\\');
                ensure_dir_tree(r.dir);
            }
            else
            {
                bool hasLocal = false;
                std::wstring local = env(L"LOCALAPPDATA", hasLocal);
                if (hasLocal && !local.empty())
                {
                    if (local.back() != L'\\' && local.back() != L'/') local.push_back(L'\\');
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
            if (has) r.role = w2u(er);
            else
            {
                r.role = "host";
                std::string t;
                if (read_text(r.dir + L"role.txt", t))
                {
                    size_t nl = t.find('\n');
                    std::string l = t.substr(0, nl);
                    std::string o;
                    for (char c : l) if (!(c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f')) o += c;
                    if (!o.empty()) r.role = o;
                }
            }
            r.cur = &r.role;
        }
    }
    void set_role_for_test(const std::string& r, const std::wstring& dir)
    {
        auto& s = rs();
        s.init = true;
        s.role = r;
        s.dir = dir;
        s.cur = &s.role;
    }

    thread_local int tl_io_error = 0;

    bool read_all(const std::wstring& path, std::string& out)
    {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) { tl_io_error = (int)GetLastError(); return false; }
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(h, &sz)) { tl_io_error = (int)GetLastError(); CloseHandle(h); return false; }
        if (sz.QuadPart < 0 || sz.QuadPart > (1LL << 30)) { tl_io_error = ERROR_FILE_TOO_LARGE; CloseHandle(h); return false; }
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

    static bool write_raw(const std::wstring& path, std::string_view bytes, DWORD disp, bool append, bool flush = false)
    {
        HANDLE h = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr, disp, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) { tl_io_error = (int)GetLastError(); return false; }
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
        if (ok) tl_io_error = 0;
        return ok;
    }

    bool write_atomic(const std::wstring& path, std::string_view bytes)
    {
        static std::atomic<uint64_t> seq{0};
        const uint64_t s = seq.fetch_add(1, std::memory_order_relaxed);
        std::wstring tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId()) + L"." + std::to_wstring(s) + L".tmp";
        if (!write_raw(tmp, bytes, CREATE_ALWAYS, false, false))
        {
            int err = tl_io_error;
            DeleteFileW(tmp.c_str());
            tl_io_error = err;
            return false;
        }
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) { tl_io_error = 0; return true; }
        DWORD mvErr = GetLastError();
        if (ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) { tl_io_error = 0; return true; }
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
            if (c == '\n' && prev != '\r') o += '\r';
            o += c;
            prev = c;
        }
        return o;
    }

    std::string tsv_unescape(std::string_view v)
    {
        if (v.find('\\') == std::string_view::npos) return std::string(v);
        std::string o;
        o.reserve(v.size());
        for (size_t i = 0; i < v.size(); ++i)
        {
            if (v[i] == '\\' && i + 1 < v.size())
            {
                char n = v[i + 1];
                if (n == '\\') { o += '\\'; ++i; continue; }
                if (n == 't') { o += '\t'; ++i; continue; }
                if (n == 'r') { o += '\r'; ++i; continue; }
                if (n == 'n') { o += '\n'; ++i; continue; }
            }
            o += v[i];
        }
        return o;
    }

    bool tsv_parse(std::string_view text, std::vector<TsvRow>& rows, std::string* err)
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
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.empty()) continue;
            c.clear();
            size_t b = 0;
            while (true)
            {
                size_t t = line.find('\t', b);
                c.push_back(line.substr(b, t == std::string_view::npos ? std::string_view::npos : t - b));
                if (t == std::string_view::npos) break;
                b = t + 1;
            }
            if (ln == 1)
            {
                if (c.size() < 3 || c[c.size() - 2] != "t" || c.back() != "v") { if (err) *err = "bad header"; return false; }
                kcols = (int)c.size() - 2;
                continue;
            }
            if ((int)c.size() != kcols + 2) { if (err) *err = "line " + std::to_string(ln) + ": " + std::to_string(c.size()) + " cells"; return false; }
            TsvRow r;
            path.clear();
            for (int k = 0; k < kcols; ++k)
            {
                if (c[k].empty()) break;
                char ty = c[k][0];
                if (ty != 's' && ty != 'i') { if (err) *err = "line " + std::to_string(ln) + ": key cell type"; return false; }
                r.ktype += ty;
                r.key.push_back(tsv_unescape(c[k].substr(1)));
                path.append(c[k]);
                path.push_back('\x1f');
            }
            if (c[kcols].size() != 1) { if (err) *err = "line " + std::to_string(ln) + ": t"; return false; }
            r.t = c[kcols][0];
            r.v = tsv_unescape(c[kcols + 1]);
            if (!paths.insert(path).second) { if (err) *err = "line " + std::to_string(ln) + ": duplicate path"; return false; }
            rows.push_back(std::move(r));
        }
        if (kcols < 0) { if (err) *err = "empty"; return false; }
        return true;
    }

    static HMODULE self_module()
    {
        HMODULE h = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&self_module), &h);
        return h;
    }
    static std::wstring res_name(std::string_view name)
    {
        std::wstring w;
        for (char c : name)
        {
            char u = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
            if (!((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9'))) u = '_';
            w += (wchar_t)u;
        }
        return w;
    }

    bool data_res(std::string_view name, std::string& out)
    {
        HMODULE m = self_module();
        if (!m) return false;
        std::wstring n = res_name(name);
        HRSRC r = FindResourceW(m, n.c_str(), MAKEINTRESOURCEW(10));
        if (!r) return false;
        HGLOBAL g = LoadResource(m, r);
        DWORD sz = SizeofResource(m, r);
        const void* p = g ? LockResource(g) : nullptr;
        if (!p) return false;
        out.assign(static_cast<const char*>(p), sz);
        return true;
    }

    static BOOL CALLBACK enum_names(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR lp)
    {
        if (!IS_INTRESOURCE(name)) reinterpret_cast<std::vector<std::string>*>(lp)->push_back(w2u(name));
        return TRUE;
    }
    std::vector<std::string> data_res_names()
    {
        std::vector<std::string> v;
        if (HMODULE m = self_module()) EnumResourceNamesW(m, MAKEINTRESOURCEW(10), enum_names, reinterpret_cast<LONG_PTR>(&v));
        return v;
    }

    namespace
    {
        struct OverlaySnap
        {
            std::string pak_sig;
            bool pack_hit = false;
            std::wstring pack_dir;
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

        OverlayState& ov_state()
        {
            static OverlayState s;
            return s;
        }

        std::wstring self_module_path()
        {
            HMODULE m = self_module();
            if (!m) return {};
            wchar_t buf[32768];
            DWORD n = GetModuleFileNameW(m, buf, (DWORD)(sizeof buf / sizeof buf[0]));
            return n ? std::wstring(buf, n) : std::wstring();
        }

        std::wstring strip_trailing_seps(std::wstring p)
        {
            while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
            return p;
        }

        std::wstring detect_mod_dir(const std::wstring& mod_file)
        {
            size_t sl = mod_file.find_last_of(L"\\/");
            if (sl == std::wstring::npos) return {};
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

        std::wstring detect_mods_pak_dir(const std::wstring& mod_file)
        {
            std::wstring p = mod_file;
            for (int i = 0; i < 10; ++i)
            {
                size_t k = p.find_last_of(L"\\/");
                if (k == std::wstring::npos) break;
                p.resize(k);
                std::wstring cand = p + L"\\Content\\Paks\\~mods";
                if (dir_ok(cand)) return cand;
            }
            return {};
        }

        void scan_pak_entries(const std::wstring& dir, const std::string& rel_prefix, std::vector<overlay::PakEntry>& out, int depth)
        {
            if (depth > 16 || dir.empty()) return;
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return;
            do
            {
                std::wstring nm(fd.cFileName);
                if (nm == L"." || nm == L"..") continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                std::string nm_u8 = w2u(nm);
                std::string rel = rel_prefix.empty() ? nm_u8 : (rel_prefix + "/" + nm_u8);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    scan_pak_entries(dir + L"\\" + nm, rel, out, depth + 1);
                    continue;
                }
                if (overlay::is_pak_ext(overlay::ascii_lower(nm_u8)))
                {
                    uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | static_cast<uint64_t>(fd.nFileSizeLow);
                    out.push_back({std::move(rel), sz});
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }

        std::vector<std::pair<std::string, std::wstring>> scan_mod_data_dirs(const std::wstring& mod_data_root)
        {
            std::vector<std::pair<std::string, std::wstring>> out;
            if (mod_data_root.empty() || !dir_ok(mod_data_root)) return out;
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((mod_data_root + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return out;
            do
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                std::wstring nm(fd.cFileName);
                if (nm == L"." || nm == L"..") continue;
                out.push_back({w2u(nm), mod_data_root + L"\\" + nm});
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            return out;
        }

        OverlaySnap overlay_snapshot()
        {
            auto& st = ov_state();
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
                    std::vector<overlay::PakEntry> paks;
                    if (!mods_pak_dir.empty() && dir_ok(mods_pak_dir))
                        scan_pak_entries(mods_pak_dir, {}, paks, 0);
                    OverlaySnap s;
                    s.pak_sig = overlay::compute_pak_sig(paks);
                    if (!mod_dir.empty() && s.pak_sig != "vanilla")
                    {
                        std::wstring pd = mod_dir + L"\\pack_data\\" + u2w(s.pak_sig);
                        if (dir_ok(pd))
                        {
                            s.pack_hit = true;
                            s.pack_dir = std::move(pd);
                        }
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
                x0::logf("io.overlay pak_sig=%s pack_hit=%d mods=%zu", snap.pak_sig.c_str(), snap.pack_hit ? 1 : 0, snap.mod_dirs.size());
            return snap;
        }
    }

    void set_overlay_dirs_for_test(const std::wstring& mod_dir, const std::wstring& mods_pak_dir)
    {
        auto& st = ov_state();
        std::lock_guard<std::mutex> lk(st.mu);
        st.test_override = true;
        st.test_mod_dir = mod_dir;
        st.test_mods_pak_dir = mods_pak_dir;
        st.init = false;
        st.snap = {};
    }

    void reset_overlay_for_test()
    {
        auto& st = ov_state();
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
}

namespace x0
{
    double now() { return ::nola::diag::now(); }
    int64_t wall_ms()
    {
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        ULARGE_INTEGER u;
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        return (int64_t)(u.QuadPart / 10000ULL);
    }
    const std::string& role()
    {
        in::role_init();
        const std::string* p = in::rs().cur.load();
        return p ? *p : in::rs().role;
    }
    const std::string& boot_role()
    {
        in::role_init();
        return in::rs().role;
    }
    bool set_session_role(std::string_view r, std::string_view why)
    {
        in::role_init();
        auto& s = in::rs();
        const std::string* want = r == "host" ? &in::kRoleHost : r == "client" ? &in::kRoleClient : &s.role;
        const std::string* was = s.cur.load();
        if (!was) was = &s.role;
        if (*was == *want) { s.cur = want; return false; }
        s.cur = want;
        auto lf_q = [](std::string_view sv) {
            if (sv.empty()) return std::string("\"\"");
            bool need = false;
            for (unsigned char c : sv)
                if (c <= ' ' || c == '"' || c == '\\') { need = true; break; }
            if (!need) return std::string(sv);
            std::string o;
            o.reserve(sv.size() + 2);
            o.push_back('"');
            for (unsigned char c : sv)
            {
                if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back((char)c); }
                else if (c == '\n') o += "\\n";
                else if (c == '\r') o += "\\r";
                else if (c == '\t') o += "\\t";
                else o.push_back((char)c);
            }
            o.push_back('"');
            return o;
        };
        logf("role.switch from=%s to=%s why=%s boot=%s", was->c_str(), want->c_str(), lf_q(why).c_str(), s.role.c_str());
        std::string a = *was, b = *want;
        for (auto& [m, cb] : in::role_cbs())
        {
            if (m != Mod::x0 && !port(m)) continue;
            try { cb(a, b); }
            catch (...) { logf(LogLevel::Error, "role.cb_err mod=%s err=exception", mod_name(m)); }
        }
        return true;
    }
    void on_role(Mod m, RoleCb cb) { in::role_cbs().push_back({m, std::move(cb)}); }
    bool is_host() { return role() == "host"; }
    bool is_client() { return role() == "client"; }
    const std::wstring& bridge_dir()
    {
        in::role_init();
        return in::rs().dir;
    }
    std::wstring bridge_file(std::wstring_view name) { return bridge_dir() + std::wstring(name); }

    namespace
    {
        std::atomic<uint8_t> g_minLogLevel{static_cast<uint8_t>(LogLevel::Info)};

        bool should_format(LogLevel lvl)
        {
            return log_enabled(lvl) || (lvl >= LogLevel::Info && fr::active());
        }

        const char* lvl_prefix(LogLevel lvl)
        {
            switch (lvl)
            {
            case LogLevel::Debug: return "[DBG] ";
            case LogLevel::Warn: return "[WARN] ";
            case LogLevel::Error: return "[ERR] ";
            default: return "";
            }
        }

        void emit_line(LogLevel lvl, std::string_view text, bool bypass_filter)
        {
            if (lvl >= LogLevel::Info || bypass_filter || log_enabled(LogLevel::Debug))
                S2FR(fr::on_log(text, static_cast<uint8_t>(lvl)));
            if (!bypass_filter && !log_enabled(lvl)) return;
            std::string line = "[NOLA:" + role() + "] " + lvl_prefix(lvl) + std::string(text);
            static std::mutex g_logMu;
            std::lock_guard<std::mutex> lk(g_logMu);
            auto& s = in::log_sink();
            if (s.out_lvl) s.out_lvl(lvl, line);
            else if (s.out) s.out(line);
            else
            {
                std::fwrite(line.data(), 1, line.size(), stdout);
                std::fputc('\n', stdout);
            }
        }

        void vlogf_to(LogLevel lvl, std::string_view every_key, double every_secs, const char* fmt, va_list a)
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
                if (n2 < 0) return;
                view = std::string_view(dyn.data(), (size_t)std::min<int>(n2, (int)dyn.size() - 1));
            }
            if (every_key.empty()) emit_line(lvl, view, false);
            else log_every(lvl, every_key, every_secs, view);
        }
    }

    namespace in
    {
        void log_direct(LogLevel lvl, std::string_view text) { emit_line(lvl, text, true); }
    }

    LogLevel log_level() { return static_cast<LogLevel>(g_minLogLevel.load(std::memory_order_relaxed)); }
    void set_log_level(LogLevel lvl) { g_minLogLevel.store(static_cast<uint8_t>(lvl), std::memory_order_relaxed); }
    bool log_enabled(LogLevel lvl) { return static_cast<uint8_t>(lvl) >= g_minLogLevel.load(std::memory_order_relaxed); }

    void log(LogLevel lvl, std::string_view text) { emit_line(lvl, text, false); }
    void log(std::string_view text) { emit_line(LogLevel::Info, text, false); }
    void logf(LogLevel lvl, const char* fmt, ...)
    {
        if (!should_format(lvl)) return;
        va_list a;
        va_start(a, fmt);
        vlogf_to(lvl, {}, 0.0, fmt, a);
        va_end(a);
    }
    void logf(const char* fmt, ...)
    {
        if (!should_format(LogLevel::Info)) return;
        va_list a;
        va_start(a, fmt);
        vlogf_to(LogLevel::Info, {}, 0.0, fmt, a);
        va_end(a);
    }
    void log_every(LogLevel lvl, std::string_view key, double secs, std::string_view text)
    {
        if (!should_format(lvl)) return;
        static std::mutex g_everyMu;
        static std::unordered_map<std::string, std::pair<double, int>> m;
        int dropped = 0;
        {
            std::lock_guard<std::mutex> lk(g_everyMu);
            auto& e = m[std::string(key)];
            double t = now();
            if (e.first != 0 && t - e.first < secs) { ++e.second; return; }
            dropped = e.second;
            e.first = t == 0 ? 1e-9 : t;
            e.second = 0;
        }
        if (dropped > 0) emit_line(lvl, std::string(text) + " suppressed=" + std::to_string(dropped), false);
        else emit_line(lvl, text, false);
    }
    void log_every(std::string_view key, double secs, std::string_view text)
    {
        log_every(LogLevel::Info, key, secs, text);
    }
    void log_everyf(LogLevel lvl, std::string_view key, double secs, const char* fmt, ...)
    {
        if (!should_format(lvl)) return;
        va_list a;
        va_start(a, fmt);
        vlogf_to(lvl, key, secs, fmt, a);
        va_end(a);
    }
    bool log_n(LogLevel lvl, int& counter, int max, std::string_view text)
    {
        if (!should_format(lvl)) return false;
        if (++counter > max) return false;
        emit_line(lvl, text, false);
        return true;
    }
    bool log_n(int& counter, int max, std::string_view text)
    {
        return log_n(LogLevel::Info, counter, max, text);
    }

    bool read_bin(const std::wstring& path, std::string& out) { return in::read_all(path, out); }
    bool read_text(const std::wstring& path, std::string& out)
    {
        std::string raw;
        if (!in::read_all(path, raw)) return false;
        out.clear();
        out.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i)
        {
            if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n') continue;
            if (raw[i] == 0x1A) break;
            out += raw[i];
        }
        return true;
    }
    bool write_bin(const std::wstring& path, std::string_view bytes, bool atomic)
    {
        if (atomic) return in::write_atomic(path, bytes);
        return in::write_raw(path, bytes, CREATE_ALWAYS, false);
    }
    bool write_text(const std::wstring& path, std::string_view text, bool atomic) { return write_bin(path, in::to_crlf(text), atomic); }
    bool append_text(const std::wstring& path, std::string_view text) { return in::write_raw(path, in::to_crlf(text), OPEN_ALWAYS, true); }
    bool file_exists(const std::wstring& path) { return in::file_ok(path); }
    bool remove_file(const std::wstring& path) { return DeleteFileW(path.c_str()) != 0; }
    int last_io_error() { return in::tl_io_error; }
    std::vector<std::string> split(std::string_view s, char sep, bool keep_empty)
    {
        std::vector<std::string> v;
        size_t b = 0;
        while (true)
        {
            size_t e = s.find(sep, b);
            std::string_view p = s.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b);
            if (keep_empty || !p.empty()) v.emplace_back(p);
            if (e == std::string_view::npos) break;
            b = e + 1;
        }
        return v;
    }

    bool tsv_d1_text(std::string_view text, std::vector<TsvRow>& rows, std::string* err) { return in::tsv_parse(text, rows, err); }
    bool tsv_d1(const std::wstring& path, std::vector<TsvRow>& rows, std::string* err)
    {
        std::string t;
        if (!in::read_all(path, t)) { if (err) *err = "cannot read"; return false; }
        return in::tsv_parse(t, rows, err);
    }
    bool tsv_plain(const std::wstring& path, std::vector<std::vector<std::string>>& rows, bool skip_header)
    {
        std::string t;
        if (!read_text(path, t)) return false;
        rows.clear();
        bool first = true;
        for (auto& l : split(t, '\n', false))
        {
            if (first && skip_header) { first = false; continue; }
            first = false;
            rows.push_back(split(l, '\t', true));
        }
        return true;
    }

    std::wstring data_file(std::wstring_view name)
    {
        return bridge_dir() + L"s2x_data\\" + std::wstring(name);
    }
    bool data(std::string_view name, std::string& out)
    {
        // Layer 1 (dev/debug): loose bridge\s2x_data\<name>
        if (in::read_all(data_file(in::u2w(name)), out)) return true;

        // Layer 4 (base): embedded vanilla RCDATA
        std::string cur;
        bool has = in::data_res(name, cur);

        // Deny-listed core tables NEVER accept pack_data or mod_data overlays.
        if (overlay::is_denied(name) || !overlay::is_safe_table_name(name))
        {
            if (!has) return false;
            out = std::move(cur);
            return true;
        }

        auto snap = in::overlay_snapshot();
        std::wstring wname = in::u2w(name);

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

        // Layer 3 (stackable mod-author compat patches): <ModDir>\mod_data\<ModName>\<name>
        for (const auto& md : snap.mod_dirs)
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

        if (!has) return false;
        out = std::move(cur);
        return true;
    }
    bool data_tsv(std::string_view name, std::vector<TsvRow>& rows, std::string* err)
    {
        std::string t;
        if (!data(name, t)) { if (err) *err = "no data " + std::string(name); return false; }
        return in::tsv_parse(t, rows, err);
    }
    bool table_res(std::string_view name, std::string& out)
    {
        if (fi("taball", 1) != 1 || !data(name, out)) return false;
        out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
        return true;
    }
    bool table(std::string_view name, std::string& out)
    {
        if (read_text(bridge_file(in::u2w(name)), out)) return true;
        return table_res(name, out);
    }
    bool release_build()
    {
        return false;
    }
    std::vector<std::string> data_names() { return in::data_res_names(); }
}
