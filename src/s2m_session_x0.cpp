#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_int.h"
#include "s2m_session.h"
#include "s2m_mod_detail.h"
#include "s2m_travel.h"
#include "s2m_damage.h"
#include "nola_hash.h"
#include "nola_time.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace
{
using namespace s2m;
using x0::Ref;

std::wstring W(const char *s)
{
    std::wstring r;
    while (*s)
        r += (wchar_t)(unsigned char)*s++;
    return r;
}

std::string u8(const std::wstring &w)
{
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring module_file()
{
    HMODULE h = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&module_file), &h))
        return {};
    wchar_t b[32768];
    DWORD n = GetModuleFileNameW(h, b, (DWORD)(sizeof b / sizeof b[0]));
    return n ? std::wstring(b, n) : std::wstring();
}

bool dir_exists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring long_path(const std::wstring &p)
{
    if (p.size() < 240 || p.rfind(L"\\\\?\\", 0) == 0)
        return p;
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\')
        return L"\\\\?\\UNC\\" + p.substr(2);
    return L"\\\\?\\" + p;
}

std::wstring lower_ws(std::wstring s)
{
    for (auto &c : s)
        c = (wchar_t)towlower(c);
    return s;
}

std::wstring install_root()
{
    std::wstring p = module_file();
    for (int i = 0; i < 8; ++i)
    {
        size_t k = p.find_last_of(L"\\/");
        if (k == std::wstring::npos)
            return {};
        p.resize(k);
        if (dir_exists(p + L"\\Content") && dir_exists(p + L"\\Binaries"))
            return p;
    }
    return {};
}

std::wstring ue4ss_dir(const std::wstring &root)
{
    std::wstring p = module_file();
    for (int i = 0; i < 8; ++i)
    {
        size_t k = p.find_last_of(L"\\/");
        if (k == std::wstring::npos)
            break;
        p.resize(k);
        size_t s = p.find_last_of(L"\\/");
        std::wstring base = s == std::wstring::npos ? p : p.substr(s + 1);
        if (lower_ws(base) == L"ue4ss" && dir_exists(p + L"\\Mods"))
            return p;
    }
    for (const wchar_t *plat : {L"\\Binaries\\Win64\\ue4ss", L"\\Binaries\\WinGDK\\ue4ss"})
        if (dir_exists(root + plat))
            return root + plat;
    return root + L"\\Binaries\\Win64\\ue4ss";
}

bool skip_name(const std::wstring &n)
{
    std::wstring l = lower_ws(n);
    auto ends = [&](const wchar_t *e) {
        size_t k = wcslen(e);
        return l.size() >= k && l.compare(l.size() - k, k, e) == 0;
    };
    return l == L"thumbs.db" || l == L".ds_store" || ends(L".log") || ends(L".tmp") || ends(L".bak") ||
           ends(L".disabled");
}

bool hash_path_buf(const std::wstring &path, std::vector<char> &buf, unsigned long long &size, uint64_t &digest)
{
    std::wstring lp = long_path(path);
    HANDLE h = CreateFileW(lp.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz))
    {
        CloseHandle(h);
        return false;
    }
    size = (unsigned long long)sz.QuadPart;
    nola::hash::Xxh64 xx;
    for (;;)
    {
        DWORD got = 0;
        if (!ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr))
        {
            CloseHandle(h);
            return false;
        }
        if (!got)
            break;
        xx.update(buf.data(), got);
    }
    CloseHandle(h);
    digest = xx.digest();
    return true;
}

bool hash_path(const std::wstring &path, unsigned long long &size, uint64_t &digest)
{
    std::vector<char> buf(1u << 20);
    return hash_path_buf(path, buf, size, digest);
}

std::string lf_q(const std::string &s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return s;
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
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
}

void scan_dir(const std::wstring &dir, const std::wstring &relPrefix, std::vector<char> &buf,
              std::vector<std::string> &lines, unsigned long long &unread, std::string &firstUnread, int depth)
{
    if (depth > 16)
        return;
    WIN32_FIND_DATAW fd{};
    std::wstring pat = long_path(dir + L"\\*");
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        std::wstring nm = fd.cFileName;
        if (nm == L"." || nm == L"..")
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        std::wstring full = dir + L"\\" + nm;
        std::wstring rel = relPrefix.empty() ? nm : (relPrefix + L"\\" + nm);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            scan_dir(full, rel, buf, lines, unread, firstUnread, depth + 1);
            continue;
        }
        if (skip_name(nm))
            continue;
        unsigned long long sz = 0;
        uint64_t dg = 0;
        if (!hash_path_buf(full, buf, sz, dg))
        {
            sz = 0;
            dg = 0;
            ++unread;
            if (firstUnread.empty())
                firstUnread = u8(rel);
        }
        lines.push_back(u8(lower_ws(rel)) + "\t" + std::to_string(sz) + "\t" + nola::hash::hex64(dg));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

struct ManifestData
{
    std::vector<std::string> lines;
    std::string digest;
    moddetail::Variants variants;
    std::string joined;
    std::string firstUnread;
    bool rootEmpty = false;
    unsigned long long unread = 0;
};

struct ManifestAsync
{
    std::once_flag started;
    std::atomic<bool> ready{false};
    bool logged = false;
    ManifestData data;
    void ensure()
    {
        std::call_once(started, [this] {
            std::thread([this] {
                ManifestData m;
                std::wstring root = install_root();
                if (root.empty())
                    m.rootEmpty = true;
                else
                {
                    std::vector<char> buf(1u << 20);
                    unsigned long long unread = 0;
                    scan_dir(root + L"\\Content\\Paks\\~mods", L"content\\paks\\~mods", buf, m.lines, unread,
                             m.firstUnread, 0);
                    std::wstring udir = ue4ss_dir(root);
                    scan_dir(udir + L"\\Mods", L"ue4ss\\mods", buf, m.lines, unread, m.firstUnread, 0);
                    // ue4ss\Mods\mods.txt is already hashed by scan_dir(udir + L"\\Mods") above.
                    // Only hash legacy ue4ss\mods.txt when present so modern UE4SS layouts do not warn unread=1.
                    const std::wstring legacyModsTxt = udir + L"\\mods.txt";
                    if (GetFileAttributesW(legacyModsTxt.c_str()) != INVALID_FILE_ATTRIBUTES)
                    {
                        unsigned long long sz = 0;
                        uint64_t dg = 0;
                        if (hash_path_buf(legacyModsTxt, buf, sz, dg))
                            m.lines.push_back(std::string("ue4ss\\mods.txt\t") + std::to_string(sz) + "\t" +
                                              nola::hash::hex64(dg));
                        else
                        {
                            ++unread;
                            if (m.firstUnread.empty())
                                m.firstUnread = "ue4ss\\mods.txt";
                        }
                    }
                    m.unread = unread;
                    std::sort(m.lines.begin(), m.lines.end());
                    for (auto &l : m.lines)
                    {
                        m.joined += l;
                        m.joined += '\n';
                    }
                    m.digest = "1,xxh64," + std::to_string(m.lines.size()) + "," +
                               nola::hash::hex64(nola::hash::xxh64(m.joined.data(), m.joined.size()));
                    m.variants = moddetail::build(m.lines);
                }
                data = std::move(m);
                ready.store(true, std::memory_order_release);
            }).detach();
        });
    }
};

ManifestAsync &manifest_async()
{
    static ManifestAsync a;
    return a;
}

std::string mod_manifest()
{
    auto &a = manifest_async();
    a.ensure();
    if (!a.ready.load(std::memory_order_acquire))
        return {};
    if (!a.logged)
    {
        a.logged = true;
        if (a.data.rootEmpty)
            x0::log(x0::LogLevel::Warn, "session.manifest ok=0 why=install_root_unresolved");
        else if (a.data.unread)
            x0::logf(x0::LogLevel::Warn, "session.manifest ok=0 why=unreadable_files unread=%llu file=%s",
                     a.data.unread, lf_q(a.data.firstUnread).c_str());
        if (!a.data.joined.empty())
            x0::write_text(x0::bridge_file(L"mod_manifest.txt"), a.data.joined);
    }
    return a.data.digest;
}

std::string mod_detail()
{
    auto &a = manifest_async();
    a.ensure();
    if (!a.ready.load(std::memory_order_acquire))
        return {};
    // Fixed-cap full/group variant; relay split_n strips #MH per-view if a header crosses MTU_SAFE.
    return moddetail::pick(a.data.variants, 0x7fffffff);
}

std::string mod_detail(int)
{
    return mod_detail();
}

std::string build_id()
{
    static std::string cached;
    if (!cached.empty())
        return cached;
    std::string ov = x0::fs("build_md5", "");
    if (!ov.empty())
    {
        cached = ov;
        return cached;
    }
    std::wstring m = module_file();
    unsigned long long sz = 0;
    uint64_t dg = 0;
    if (!m.empty() && hash_path(m, sz, dg))
        cached = nola::hash::hex64(dg);
    else
    {
        cached = nola::hash::hex64(nola::hash::xxh64(__DATE__ " " __TIME__));
        x0::log(x0::LogLevel::Warn, "session.build_id ok=0 why=module_hash_unavailable fallback=compile_time");
    }
    return cached;
}

class XEnv : public Env
{
  public:
    double clock() override
    {
        return x0::now();
    }
    long long unixTime() override
    {
        return x0::wall_ms() / 1000;
    }
    long long wallMs() override
    {
        return x0::wall_ms();
    }
    void log(const std::string &l) override
    {
        x0::log(l);
    }
    void log(nola::LogLevel lvl, const std::string &l) override
    {
        x0::log(lvl, l);
    }
    void screen(const char *id, const std::string &t, double s) override
    {
        x0::ui_msg(id, t, s);
    }
    void screenClear(const char *id) override
    {
        x0::screen_text_clear(id);
    }
    bool host() override
    {
        return x0::is_host();
    }
    bool coop() override
    {
        return x0::coop();
    }

    double fnum(const char *k, double d) override
    {
        x0::Val v = x0::flag(k);
        return v.k == x0::Val::i || v.k == x0::Val::f ? v.num() : d;
    }
    std::string fstr(const char *k, const std::string &d) override
    {
        x0::Val v = x0::flag(k);
        return v.k == x0::Val::nil ? d : v.str();
    }
    int ftype(const char *k) override
    {
        x0::Val v = x0::flag(k);
        return v.k == x0::Val::nil ? 0 : v.k == x0::Val::s ? 2 : 1;
    }
    Val fget(const char *k) override
    {
        x0::Val v = x0::flag(k);
        Val r;
        if (v.k == x0::Val::s)
        {
            r.t = 2;
            r.s = v.sv;
        }
        else if (v.k != x0::Val::nil)
        {
            r.t = 1;
            r.n = v.num();
        }
        return r;
    }
    void fset(const char *k, const Val &v) override
    {
        if (v.t == 2)
            x0::fset(k, x0::Val::S(v.s), "hostcfg");
        else if (v.n == (double)(int64_t)v.n)
            x0::fset(k, x0::Val::I((int64_t)v.n), "hostcfg");
        else
            x0::fset(k, x0::Val::F(v.n), "hostcfg");
    }

    bool x1part(const char *tag, std::string &out) override
    {
        return x0::rpart(tag, out);
    }
    int remoteWx() override
    {
        const x0::Snap &s = x0::remote();
        return s.ok ? s.wx : -1;
    }
    bool remoteTod(const char *key, double &out) override
    {
        const x0::Snap &s = x0::remote();
        if (!s.ok)
            return false;
        out = std::string(key) == "gt" ? s.gt : s.wt;
        return true;
    }
    bool remote(RemoteInfo &o) override
    {
        const x0::Snap &s = x0::remote();
        const x0::Peer &pr = x0::peer();
        if (!s.ok)
        {
            if (!pr.left)
                return false;
            o = RemoteInfo{};
            o.left = pr.left;
            o.bye = pr.bye;
            o.local = pr.local;
            return true;
        }
        o.recv = s.recv;
        if (s.t >= 0)
            o.t = s.t;
        else
            o.t.reset();
        o.sid = s.sid;
        o.left = pr.left;
        o.bye = pr.bye;
        o.local = pr.local;
        o.hello.clear();
        o.manifest.clear();
        o.detail.clear();
        size_t p = s.x1raw.find("#H:");
        if (p != std::string::npos)
        {
            size_t e = s.x1raw.find('#', p + 3);
            o.hello = s.x1raw.substr(p + 3, e == std::string::npos ? std::string::npos : e - p - 3);
        }
        size_t q = s.x1raw.find("#HM:");
        if (q != std::string::npos)
        {
            size_t e = s.x1raw.find('#', q + 4);
            o.manifest = s.x1raw.substr(q + 4, e == std::string::npos ? std::string::npos : e - q - 4);
        }
        size_t z = s.x1raw.find("#MH:");
        if (z != std::string::npos)
        {
            size_t e = s.x1raw.find('#', z + 4);
            o.detail = s.x1raw.substr(z + 4, e == std::string::npos ? std::string::npos : e - z - 4);
        }
        return true;
    }
    bool remotePos(RemotePos &o) override
    {
        const x0::Snap &s = x0::remote();
        if (!s.ok || !s.has_pos)
            return false;
        o.x = s.x;
        o.y = s.y;
        o.z = s.z;
        o.yaw = s.yaw;
        o.recv = s.recv;
        return true;
    }
    int views() override
    {
        return x0::views();
    }
    bool x1partView(int v, const char *tag, std::string &out) override
    {
        return x0::rpart(tag, out, v);
    }
    bool remotePosView(int v, RemotePos &o) override
    {
        if (v == 0)
            return remotePos(o);
        const x0::Snap &s = x0::remote(v);
        if (!s.ok || !s.has_pos)
            return false;
        o.x = s.x;
        o.y = s.y;
        o.z = s.z;
        o.yaw = s.yaw;
        o.recv = s.recv;
        return true;
    }
    int viewState(int v) override
    {
        return static_cast<int>(x0::peer(v).state);
    }
    int myPid() override
    {
        return x0::my_pid();
    }
    int maxClients() override
    {
        return x0::max_clients();
    }
    int viewPid(int v) override
    {
        if (x0::views() <= 1 && v == 0)
            return x0::is_host() ? 1 : 0;
        return x0::view_pid(v);
    }
    bool remoteView(int v, RemoteInfo &o) override
    {
        if (v == 0)
            return remote(o);
        const x0::Snap &s = x0::remote(v);
        const x0::Peer &pr = x0::peer(v);
        if (!s.ok)
        {
            if (!pr.left)
                return false;
            o = RemoteInfo{};
            o.left = pr.left;
            o.bye = pr.bye;
            o.local = pr.local;
            return true;
        }
        o.recv = s.recv;
        if (s.t >= 0)
            o.t = s.t;
        else
            o.t.reset();
        o.sid = s.sid;
        o.left = pr.left;
        o.bye = pr.bye;
        o.local = pr.local;
        o.hello.clear();
        o.manifest.clear();
        o.detail.clear();
        size_t p = s.x1raw.find("#H:");
        if (p != std::string::npos)
        {
            size_t e = s.x1raw.find('#', p + 3);
            o.hello = s.x1raw.substr(p + 3, e == std::string::npos ? std::string::npos : e - p - 3);
        }
        size_t q = s.x1raw.find("#HM:");
        if (q != std::string::npos)
        {
            size_t e = s.x1raw.find('#', q + 4);
            o.manifest = s.x1raw.substr(q + 4, e == std::string::npos ? std::string::npos : e - q - 4);
        }
        size_t z = s.x1raw.find("#MH:");
        if (z != std::string::npos)
        {
            size_t e = s.x1raw.find('#', z + 4);
            o.detail = s.x1raw.substr(z + 4, e == std::string::npos ? std::string::npos : e - z - 4);
        }
        return true;
    }
    void onPeerSilent() override
    {
    }
    void onNewSession() override
    {
    }
    std::string myNonce() override
    {
        return x0::my_nonce();
    }
    std::string modVer() override
    {
        return x0::fs("main_ver", "v37-b53");
    }
    std::string coreVer() override
    {
        return x0::fs("core_ver", "b205");
    }
    std::string buildMd5() override
    {
        return build_id();
    }
    std::string modManifest() override
    {
        return mod_manifest();
    }
    std::string modDetail() override
    {
        return mod_detail();
    }
    std::string modDetailForBudget(int budget) override
    {
        return mod_detail(budget);
    }
    int modDetailBudget() override
    {
        return 0x7fffffff;
    }

    bool readClock(Clock &c) override
    {
        Ref tm = x0::first_of(L"TimeManager");
        if (!tm)
            return false;
        double gs;
        if (!x0::prop(tm, "GameTimeSeconds", gs))
            return false;
        c.gs = gs;
        int h, m;
        float s;
        if (x0::prop(tm, "GameHours", h) && x0::prop(tm, "GameMinutes", m) && x0::prop(tm, "GameSecondsClamped", s))
            c.wt = h * 3600.0 + m * 60.0 + s;
        else
            c.wt.reset();
        return true;
    }
    int targetWeather() override
    {
        Ref w = x0::first_of(L"WeatherController");
        if (!w)
            return -1;
        uint8_t t;
        return x0::prop(w, "CurrentWeatherData.TargetWeather", t) ? t : -1;
    }
    bool getReqDur(double &d) override
    {
        Ref w = x0::first_of(L"WeatherController");
        float f;
        if (!w || !x0::prop(w, "CurrentWeatherData.RequestedWeatherDuration", f))
            return false;
        d = f;
        return true;
    }
    bool setReqDur(double d) override
    {
        Ref w = x0::first_of(L"WeatherController");
        return w && x0::prop_set(w, "CurrentWeatherData.RequestedWeatherDuration", (float)d);
    }
    SetTime cmdSetTime(int h, int m, int s, bool weather) override
    {
        Ref mgr = x0::first_of(L"CustomConsoleManagerAA");
        if (!mgr)
            return SetTime::NoMgr;
        x0::Call c(mgr, weather ? L"XSetWeatherTime" : L"XSetGameTime");
        c.i(L"Hour", h).i(L"Minute", m).i(L"Second", s);
        return c.run() ? SetTime::Ok : SetTime::Fail;
    }
    bool cmdWeather(bool force, int w) override
    {
        Ref mgr = x0::first_of(L"CustomConsoleManagerDR");
        if (!mgr)
            return false;
        x0::Call c(mgr, force ? L"XForceWeather" : L"XSwitchToWeather");
        c.i(L"WeatherType", w);
        return c.run();
    }
    bool cmdEm(const char *fn) override
    {
        Ref mgr = x0::first_of(L"CustomConsoleManagerSM");
        return mgr && x0::call0(mgr, W(fn).c_str());
    }
    bool cmdStartSleep() override
    {
        Ref mgr = x0::first_of(L"CustomConsoleManagerMP");
        return mgr && x0::call0(mgr, L"XStartSleep");
    }
    bool cmdSkipHours(int h) override
    {
        Ref mgr = x0::first_of(L"CustomConsoleManagerIK");
        if (!mgr)
            return false;
        x0::Call c(mgr, L"XSkipTimeHours");
        c.f(L"Hours", (float)h);
        return c.run();
    }
    bool cmdUnkillable(const std::string &uid, bool on) override
    {
        Ref mgr = x0::first_of(L"CustomConsoleManagerBuild");
        if (!mgr)
            return false;
        x0::Call c(mgr, L"XSetEntityUnkillableByUID");
        c.i(L"EntityUID", atoll(uid.c_str())).b(L"bGodModeState", on);
        return c.run();
    }
    int emissionActive() override
    {
        Ref med = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
        if (!med)
            return -1;
        x0::Call c(med, L"IsEmissionActive");
        return c.run() ? (c.rb() ? 1 : 0) : -1;
    }

    Ref ioRef()
    {
        return x0::first_of(L"BP_Stalker2Character_C");
    }
    Ref pcRef()
    {
        return x0::first_of(L"PlayerController");
    }
    Ref anyRef()
    {
        Ref p = ioRef();
        if (p)
            return p;
        Ref pc = pcRef();
        return pc ? x0::call_o(pc, L"K2_GetPawn") : Ref{};
    }
    bool ioPawn(uintptr_t &a) override
    {
        Ref p = ioRef();
        if (!p)
            return false;
        a = (uintptr_t)p.address();
        return true;
    }
    bool anyPawn(uintptr_t &a) override
    {
        Ref p = anyRef();
        if (!p)
            return false;
        a = (uintptr_t)p.address();
        return true;
    }
    bool callF(const wchar_t *fn, double &out)
    {
        Ref p = ioRef();
        if (!p)
            return false;
        x0::Call c(p, fn);
        if (!c.run())
            return false;
        out = c.rf();
        return true;
    }
    bool pawnSleeping() override
    {
        Ref p = ioRef();
        return p && x0::call_b(p, L"IsSleeping", false);
    }
    bool pawnAlive(bool &v) override
    {
        Ref p = ioRef();
        if (!p)
            return false;
        x0::Call c(p, L"IsAlive");
        if (!c.run())
            return false;
        v = c.rb();
        return true;
    }
    bool pawnHp(double &v) override
    {
        return callF(L"GetHP", v);
    }
    bool pawnGuid(std::string &uid) override
    {
        Ref p = ioRef();
        Ref med = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
        if (!p || !med)
            return false;
        x0::Call c(med, L"GetGUID");
        c.o(L"Actor", p);
        if (!c.run())
            return false;
        uid = std::to_string(c.ri());
        return true;
    }
    bool getSleepiness(double &v) override
    {
        return callF(L"GetCurrentSleepinessPoints", v);
    }
    bool setSleepiness(double v) override
    {
        Ref p = ioRef();
        if (!p)
            return false;
        x0::Call c(p, L"SetCurrentSleepinessPoints");
        c.f(L"SleepinessPoints", (float)v);
        return c.run();
    }
    bool getHunger(double &v) override
    {
        return callF(L"GetCurrentHungerPoints", v);
    }
    bool forceSetHp(double v) override
    {
        Ref p = ioRef();
        if (!p)
            return false;
        x0::Call c(p, L"ForceSetHP");
        c.i(L"HP", (int64_t)v);
        return c.run();
    }
    bool localPos(double &x, double &y, double &z) override
    {
        Ref p = ioRef();
        x0::Vec3 v;
        if (!p || !x0::call_v(p, L"K2_GetActorLocation", v))
            return false;
        x = v.x;
        y = v.y;
        z = v.z;
        return true;
    }
    bool tpfNow(double x, double y, double z, double yaw, const char *why) override
    {
        return x0::port(x0::Mod::travel) && s2m_travel_pull_now(x, y, z, yaw, why ? why : "");
    }

    std::map<std::string, Ref> bedRefs_;
    void beds(std::vector<Bed> &out) override
    {
        bedRefs_.clear();
        for (const Ref &b : x0::all_of(L"BedView"))
        {
            std::string key = x0::full_name(b);
            if (key.empty())
                key = x0::obj_name(b);
            Ref mesh;
            if (key.empty() || !x0::prop(b, "BedMeshComponent", mesh) || !mesh)
                continue;
            Bed e;
            e.key = key;
            x0::Call c(mesh, L"GetCollisionEnabled");
            e.cur = c.run() ? (int)c.ri() : -1;
            bedRefs_[key] = mesh;
            out.push_back(e);
        }
    }
    bool bedSet(const std::string &key, int v) override
    {
        auto it = bedRefs_.find(key);
        if (it == bedRefs_.end() || !it->second)
            return false;
        x0::Call c(it->second, L"SetCollisionEnabled");
        c.i(L"NewType", v);
        return c.run();
    }

    bool nodeathDead() override
    {
        return x0::iface().nd_dead && x0::iface().nd_dead();
    }
    bool lifeDown() override
    {
        return x0::iface().local_downed && x0::iface().local_downed();
    }
    std::string ftLock() override
    {
        if (x0::port(x0::Mod::travel))
        {
            std::string lk = s2m_travel_ft_lock();
            if (!lk.empty())
                return lk;
        }
        return x0::story_locked() ? "dialog" : "";
    }
    bool cineGodHeld() override
    {
        return x0::fi("godown", 1) == 1 &&
               ((x0::port(x0::Mod::travel) && s2m_travel_god_held()) || s2m_damage_god_held());
    }

    Ref worldRef()
    {
        return x0::world();
    }
    std::string hcKeys() override
    {
        return x0::in::hc_keys();
    }
    bool gamePaused(bool &paused) override
    {
        Ref w = worldRef();
        Ref gs = x0::find_path(L"/Script/Engine.Default__GameplayStatics");
        if (!w || !gs)
            return false;
        x0::Call c(gs, L"IsGamePaused");
        c.o(L"WorldContextObject", w);
        if (!c.run())
            return false;
        paused = c.rb();
        return true;
    }
    bool setGamePaused(bool paused, bool &ret) override
    {
        Ref w = worldRef();
        Ref gs = x0::find_path(L"/Script/Engine.Default__GameplayStatics");
        if (!w || !gs)
            return false;
        x0::Call c(gs, L"SetGamePaused");
        c.o(L"WorldContextObject", w).b(L"bPaused", paused);
        if (!c.run())
            return false;
        ret = c.rb();
        return true;
    }
    bool inCinematic() override
    {
        Ref pc = pcRef(), ch = x0::first_of(L"PC");
        bool cin = false;
        return pc && ch && x0::prop(ch, "bInCinematicSequence", cin) && cin &&
               x0::call_b(pc, L"IsMoveInputIgnored", false);
    }
};

XEnv g_env;
std::unique_ptr<Session> g_session;
} // namespace

extern "C" bool s2m_session_em_nosave()
{
    return g_session && x0::port(x0::Mod::session) && g_session->emNoSave();
}
extern "C" bool s2m_session_em_god()
{
    return g_session && x0::port(x0::Mod::session) && g_session->emGod();
}
extern "C" void s2m_session_em_save_begin(const char *why)
{
    if (g_session && x0::port(x0::Mod::session))
        g_session->emSaveBegin(why);
}
extern "C" void s2m_session_em_save_end(const char *why)
{
    if (g_session && x0::port(x0::Mod::session))
        g_session->emSaveEnd(why);
}
extern "C" bool s2m_session_em_resume_manual()
{
    if (g_session)
        return g_session->emResumeManual();
    bool ok = g_env.cmdEm("XResumeScheduledEmission");
    x0::logf("session.em_resume ok=%d act=manual_no_session cmd=XResumeScheduledEmission", ok ? 1 : 0);
    return ok;
}
extern "C" void s2m_session_clock_ping()
{
    if (g_session)
        g_session->clockPing();
}
extern "C" bool s2m_session_hc_adopted(const char *key)
{
    return g_session && key && g_session->hcAdopted(key);
}
extern "C" void s2m_session_clock_state(char *out, int n)
{
    if (!out || n <= 0)
        return;
    std::string s = g_session ? g_session->clockState() : std::string("session.clock_state ok=0 why=no_session");
    if ((int)s.size() >= n)
        s.resize((size_t)n - 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
}

namespace
{
bool time_local(long long w, long long &o)
{
    return g_session && g_session->sentinelLocal(w, o);
}
bool time_peer(long long w, long long &o)
{
    return g_session && g_session->sentinelPeer(w, o);
}
bool time_peer_view(int v, long long w, long long &o)
{
    return g_session && g_session->sentinelPeerView(v, w, o);
}
} // namespace

X0_MODULE(session)
{
    g_session = session_create(g_env);
    nola::time::bind({time_local, time_peer, time_peer_view});
    Session *s = g_session.get();
    x0::every(x0::Mod::session, "session100", x0::Rate::t100, [s] {
        if (x0::port(x0::Mod::session))
            s->tick100();
    });
    x0::every(x0::Mod::session, "session1000", x0::Rate::t1000, [s] {
        if (x0::port(x0::Mod::session))
            s->tick1000();
    });
    x0::on_snap(x0::Mod::session, [s](const x0::Snap &) {
        if (x0::port(x0::Mod::session))
            s->onSnapshot();
    });
    x0::on_tag(x0::Mod::session, "HC", [s](std::string_view val, const x0::Snap &) {
        if (x0::port(x0::Mod::session))
            s->onHc(std::string(val));
    });
    x0::on_tag_view(x0::Mod::session, "CK", [s](std::string_view val, const x0::Snap &, int v) {
        if (x0::port(x0::Mod::session))
            s->onClock(v, std::string(val));
    });
    x0::on_tag_view(x0::Mod::session, "CR", [s](std::string_view val, const x0::Snap &, int v) {
        if (x0::port(x0::Mod::session))
            s->onClockReply(v, std::string(val));
    });
    x0::own_tag(x0::Mod::session, "H", [s] { return s->outHello().substr(3); });
    x0::own_tag(x0::Mod::session, "HM", [s] { return s->outManifest(); });
    x0::own_tag(x0::Mod::session, "MH", [s] { return s->outManifestDetail(); });
    x0::own_tag(x0::Mod::session, "@time", [s] { return s->headTimeFields(); });
    x0::own_tag(x0::Mod::session, "E", [s] {
        std::string o = s->outEm();
        return o.size() > 3 ? o.substr(3) : std::string();
    });
    x0::own_tag(x0::Mod::session, "SL", [s] {
        std::string o = s->outTail();
        size_t p = o.find("#SL:");
        if (p == std::string::npos)
            return std::string();
        size_t e = o.find('#', p + 4);
        return o.substr(p + 4, e == std::string::npos ? std::string::npos : e - p - 4);
    });
    x0::own_tag(x0::Mod::session, "SB", [s] {
        std::string o = s->outTail();
        size_t p = o.find("#SB:");
        if (p == std::string::npos)
            return std::string();
        size_t e = o.find('#', p + 4);
        return o.substr(p + 4, e == std::string::npos ? std::string::npos : e - p - 4);
    });
    x0::own_tag(x0::Mod::session, "HC", [s] {
        std::string o = s->outHc();
        return o.size() > 4 ? o.substr(4) : std::string();
    });
    x0::own_tag(x0::Mod::session, "CK", [s] {
        std::string o = s->outClock();
        return o.size() > 4 ? o.substr(4) : std::string();
    });
    x0::own_tag(x0::Mod::session, "CR", [s] {
        std::string o = s->outClockReply();
        return o.size() > 4 ? o.substr(4) : std::string();
    });
    x0::own_tag_hub(x0::Mod::session, "CK", [s](int v) {
        std::string o = s->outClockView(v);
        return o.size() > 4 ? o.substr(4) : std::string();
    });
    x0::own_tag_hub(x0::Mod::session, "CR", [s](int v) {
        std::string o = s->outClockReplyView(v);
        return o.size() > 4 ? o.substr(4) : std::string();
    });
    x0::status(x0::Mod::session, [s] { return s->status(); });
    x0::in::flags_set_hc_hook({[s](const std::string &key, x0::Val &out) -> bool {
                                   Val v;
                                   if (!s->hcOwn(key, v))
                                       return false;
                                   if (v.t == 2)
                                       out = x0::Val::S(v.s);
                                   else if (v.t == 1)
                                       out = x0::Val::F(v.n);
                                   else
                                       out = x0::Val{};
                                   return true;
                               },
                               [s](const std::string &key, const x0::Val &nv) {
                                   Val v;
                                   if (nv.k == x0::Val::s)
                                   {
                                       v.t = 2;
                                       v.s = nv.sv;
                                   }
                                   else if (nv.k != x0::Val::nil)
                                   {
                                       v.t = 1;
                                       v.n = nv.num();
                                   }
                                   s->hcSetOwn(key, v);
                               }});
    std::string k = x0::in::hc_keys();
    if (k.empty())
        k = Session::kHcKeys;
    size_t i = 0;
    while (i < k.size())
    {
        size_t j = k.find(' ', i);
        if (j == std::string::npos)
            j = k.size();
        x0::on_flag(x0::Mod::session, k.substr(i, j - i),
                    [s](const std::string &key, const x0::Val &, const x0::Val &after) {
                        Val v;
                        if (after.k == x0::Val::s)
                        {
                            v.t = 2;
                            v.s = after.sv;
                        }
                        else if (after.k != x0::Val::nil)
                        {
                            v.t = 1;
                            v.n = after.num();
                        }
                        s->onFlagChanged(key, v);
                    });
        i = j + 1;
    }
}
