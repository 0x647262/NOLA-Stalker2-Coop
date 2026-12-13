#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot_logic.h"
#include "s2x_hot_reg.h"
#include "s2x_int.h"
#include "s2x_istate_nat.h"
#include "s2m_session.h"
#include "s2m_lshold_api.h"
#include "s2m_mod_detail.h"
#include "s2m_travel.h"
#include "s2m_damage.h"
#include "s2m_cine_x0.h"
#include "s2r_net.h"
#include "s2r_steam.h"
#include "s2r_x0.h"
#include "nola_hash.h"
#include "nola_seh.h"
#include "nola_time.h"
#include "s2m_digest_logic.h"
#include "s2m_items.h"
#include "s2m_quest.h"
#include "s2m_vault.h"
#include "s2n_nat.h"
#include "s2n_offsets.h"
#include "s2x_fr.h"

namespace s2m
{
uint64_t world_digest();
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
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
#include "nola_utf.h"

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
    return nola::utf::w2u(w);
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

bool hash_path_buf(const std::wstring &path, std::vector<char> &buf, unsigned long long &size, uint64_t &digest,
                   const std::atomic<bool> *stopReq = nullptr)
{
    if (stopReq && stopReq->load(std::memory_order_relaxed))
        return false;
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
        if (stopReq && stopReq->load(std::memory_order_relaxed))
        {
            CloseHandle(h);
            return false;
        }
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

using nola::lf_q;

void scan_dir(const std::wstring &dir, const std::wstring &relPrefix, const std::string &activePakSig,
              std::vector<char> &buf, std::vector<std::string> &lines, unsigned long long &unread,
              std::string &firstUnread, unsigned long long &scannedBytes, int depth, const std::atomic<bool> *stopReq)
{
    if (depth > 16 || (stopReq && stopReq->load(std::memory_order_relaxed)))
        return;
    const std::string relDirLow = u8(lower_ws(relPrefix));
    WIN32_FIND_DATAW fd{};
    std::wstring pat = long_path(dir + L"\\*");
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (stopReq && stopReq->load(std::memory_order_relaxed))
            break;
        std::wstring nm = fd.cFileName;
        if (nm == L"." || nm == L"..")
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        const std::string nmLow = u8(lower_ws(nm));
        std::wstring full = dir + L"\\" + nm;
        std::wstring rel = relPrefix.empty() ? nm : (relPrefix + L"\\" + nm);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (moddetail::skip_manifest_dir(relDirLow, nmLow, activePakSig))
                continue;
            scan_dir(full, rel, activePakSig, buf, lines, unread, firstUnread, scannedBytes, depth + 1, stopReq);
            continue;
        }
        if (moddetail::skip_manifest_file(relDirLow, nmLow))
            continue;
        unsigned long long sz = 0;
        uint64_t dg = 0;
        if (!hash_path_buf(full, buf, sz, dg, stopReq))
        {
            if (stopReq && stopReq->load(std::memory_order_relaxed))
                break;
            sz = 0;
            dg = 0;
            ++unread;
            if (firstUnread.empty())
                firstUnread = u8(rel);
        }
        else
        {
            scannedBytes += sz;
        }
        lines.push_back(u8(lower_ws(rel)) + "\t" + std::to_string(sz) + "\t" + nola::hash::hex64(dg));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

struct ManifestData
{
    std::vector<std::string> lines;
    std::vector<std::string> binMods;
    std::string digest;
    moddetail::Variants variants;
    std::string joined;
    std::string firstUnread;
    bool rootEmpty = false;
    unsigned long long unread = 0;
};

void scan_win64_mods(const std::wstring &win64Dir, std::vector<char> &buf, std::vector<std::string> &lines,
                     std::vector<std::string> &binMods, unsigned long long &unread, std::string &firstUnread,
                     unsigned long long &scannedBytes, const std::atomic<bool> *stopReq)
{
    if (!dir_exists(win64Dir))
        return;
    auto add_hashed = [&](const wchar_t *name, const char *rel) {
        std::wstring full = win64Dir + L"\\" + name;
        if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES)
            return false;
        unsigned long long sz = 0;
        uint64_t dg = 0;
        if (hash_path_buf(full, buf, sz, dg, stopReq))
        {
            scannedBytes += sz;
            lines.push_back(std::string(rel) + "\t" + std::to_string(sz) + "\t" + nola::hash::hex64(dg));
        }
        else if (!(stopReq && stopReq->load(std::memory_order_relaxed)))
        {
            ++unread;
            if (firstUnread.empty())
                firstUnread = rel;
        }
        return true;
    };
    if (add_hashed(L"hid.dll", "binaries\\win64\\hid.dll"))
        add_hashed(L"TrueLedgeGrab.ini", "binaries\\win64\\trueledgegrab.ini");

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(long_path(win64Dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (stopReq && stopReq->load(std::memory_order_relaxed))
            break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring l = lower_ws(fd.cFileName);
        auto isProxy = [&]() {
            return l == L"version.dll" || l == L"dxgi.dll" || l == L"stalker2perffix.ini" ||
                   l.rfind(L"amd_fidelityfx_", 0) == 0 || l == L"hid.dll" || l == L"trueledgegrab.ini" ||
                   l == L"dinput8.dll" || l == L"winmm.dll" || l == L"xinput1_3.dll";
        };
        if (isProxy())
            binMods.push_back(u8(l));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(binMods.begin(), binMods.end());
}

struct ManifestState
{
    std::atomic<bool> ready{false};
    std::atomic<bool> stopReq{false};
    std::atomic<bool> started{false};
    bool logged = false;
    ManifestData data;
    std::mutex thMu;
    std::thread th;
};

std::shared_ptr<ManifestState> &manifest_state()
{
    static auto *g_man = new std::shared_ptr<ManifestState>(std::make_shared<ManifestState>());
    return *g_man;
}

std::string mod_bin_list()
{
    auto st = manifest_state();
    if (!st || !st->ready.load(std::memory_order_acquire))
        return {};
    std::string list;
    for (size_t i = 0; i < st->data.binMods.size(); ++i)
        list += (i ? "," : "") + st->data.binMods[i];
    return list;
}

void manifest_shutdown()
{
    auto st = manifest_state();
    if (!st || !st->started.load(std::memory_order_acquire))
        return;
    st->stopReq.store(true, std::memory_order_release);
    std::thread th;
    {
        std::lock_guard<std::mutex> lk(st->thMu);
        if (!st->th.joinable())
            return;
        th = std::move(st->th);
    }
    HANDLE h = reinterpret_cast<HANDLE>(th.native_handle());
    if (h && WaitForSingleObject(h, 250) == WAIT_OBJECT_0)
        th.join();
    else
        th.detach();
}

std::shared_ptr<ManifestState> ensure_manifest()
{
    auto st = manifest_state();
    static std::once_flag once;
    std::call_once(once, [st] {
        nola::threads::stats().manifest.store(static_cast<uint8_t>(nola::threads::ManifestStateKind::run),
                                              std::memory_order_relaxed);
        st->started.store(true, std::memory_order_release);
        x0::hot::on_shutdown([] { manifest_shutdown(); });
        std::lock_guard<std::mutex> lk(st->thMu);
        st->th = std::thread([st] {
            const auto t0 = std::chrono::steady_clock::now();
            ManifestData m;
            unsigned long long scannedBytes = 0;
            std::wstring root = install_root();
            if (root.empty())
                m.rootEmpty = true;
            else
            {
                // Active pak sig gates pack_data\<sig> in the manifest; captured once for the whole scan.
                std::string activePakSig = x0::in::overlay_pak_sig();
                std::transform(activePakSig.begin(), activePakSig.end(), activePakSig.begin(),
                               [](unsigned char c) { return (char)std::tolower(c); });
                std::vector<char> buf(1u << 20);
                unsigned long long unread = 0;
                scan_dir(root + L"\\Content\\Paks\\~mods", L"content\\paks\\~mods", activePakSig, buf, m.lines, unread,
                         m.firstUnread, scannedBytes, 0, &st->stopReq);
                scan_dir(root + L"\\Content\\Paks\\LogicMods", L"content\\paks\\logicmods", activePakSig, buf, m.lines,
                         unread, m.firstUnread, scannedBytes, 0, &st->stopReq);
                scan_win64_mods(root + L"\\Binaries\\Win64", buf, m.lines, m.binMods, unread, m.firstUnread,
                                scannedBytes, &st->stopReq);
                std::wstring udir = ue4ss_dir(root);
                scan_dir(udir + L"\\Mods", L"ue4ss\\mods", activePakSig, buf, m.lines, unread, m.firstUnread,
                         scannedBytes, 0, &st->stopReq);
                // ue4ss\Mods\mods.txt is already hashed by scan_dir(udir + L"\\Mods") above.
                // Only hash legacy ue4ss\mods.txt when present so modern UE4SS layouts do not warn unread=1.
                const std::wstring legacyModsTxt = udir + L"\\mods.txt";
                if (!st->stopReq.load(std::memory_order_relaxed) &&
                    GetFileAttributesW(legacyModsTxt.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    unsigned long long sz = 0;
                    uint64_t dg = 0;
                    if (hash_path_buf(legacyModsTxt, buf, sz, dg, &st->stopReq))
                    {
                        scannedBytes += sz;
                        m.lines.push_back(std::string("ue4ss\\mods.txt\t") + std::to_string(sz) + "\t" +
                                          nola::hash::hex64(dg));
                    }
                    else if (!st->stopReq.load(std::memory_order_relaxed))
                    {
                        ++unread;
                        if (m.firstUnread.empty())
                            m.firstUnread = "ue4ss\\mods.txt";
                    }
                }
                if (st->stopReq.load(std::memory_order_relaxed))
                {
                    double ms =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    nola::threads::stats().manifest.store(static_cast<uint8_t>(nola::threads::ManifestStateKind::abort),
                                                          std::memory_order_relaxed);
                    x0::logf("session.manifest_abort why=shutdown files=%zu ms=%.1f", m.lines.size(), ms);
                    return;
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
            if (st->stopReq.load(std::memory_order_relaxed))
            {
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                nola::threads::stats().manifest.store(static_cast<uint8_t>(nola::threads::ManifestStateKind::abort),
                                                      std::memory_order_relaxed);
                x0::logf("session.manifest_abort why=shutdown files=%zu ms=%.1f", m.lines.size(), ms);
                return;
            }
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            x0::logf("session.manifest_done files=%zu unread=%llu scanned_mb=%.1f ms=%.1f digest=%s", m.lines.size(),
                     m.unread, static_cast<double>(scannedBytes) / (1024.0 * 1024.0), ms,
                     lf_q(m.digest.empty() ? "-" : m.digest).c_str());
            st->data = std::move(m);
            st->ready.store(true, std::memory_order_release);
            nola::threads::stats().manifest.store(static_cast<uint8_t>(nola::threads::ManifestStateKind::done),
                                                  std::memory_order_relaxed);
        });
    });
    return st;
}

std::string mod_manifest()
{
    auto st = ensure_manifest();
    if (!st->ready.load(std::memory_order_acquire))
        return {};
    if (!st->logged)
    {
        st->logged = true;
        if (st->data.rootEmpty)
            x0::log(x0::LogLevel::Warn, "session.manifest ok=0 why=install_root_unresolved");
        else if (st->data.unread)
            x0::logf(x0::LogLevel::Warn, "session.manifest ok=0 why=unreadable_files unread=%llu file=%s",
                     st->data.unread, lf_q(st->data.firstUnread).c_str());
        if (!st->data.binMods.empty())
        {
            std::string list;
            for (size_t i = 0; i < st->data.binMods.size(); ++i)
                list += (i ? "," : "") + st->data.binMods[i];
            x0::logf("session.bin_mods count=%zu files=%s", st->data.binMods.size(), lf_q(list).c_str());
        }
        if (!st->data.joined.empty())
            x0::write_text(x0::bridge_file(L"mod_manifest.txt"), st->data.joined);
    }
    return st->data.digest;
}

std::string mod_detail()
{
    auto st = ensure_manifest();
    if (!st->ready.load(std::memory_order_acquire))
        return {};
    // Fixed-cap full/group variant; relay split_n strips #MH per-view if a header crosses MTU_SAFE.
    return moddetail::pick(st->data.variants, 0x7fffffff);
}

std::string mod_detail(int)
{
    return mod_detail();
}

std::string build_id()
{
    bool usedFallback = false;
    std::string id = nola::hash::self_build_id(x0::fs("build_md5", ""), &usedFallback);
    static bool warned = false;
    if (usedFallback && !warned)
    {
        warned = true;
        x0::log(x0::LogLevel::Warn, "session.build_id ok=0 why=module_hash_unavailable fallback=compile_time");
    }
    return id;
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
    double viewLastRxAge(int v) override
    {
        s2r::Stats st;
        if (!s2r::x0_stats(st) || v < 0 || v >= s2r::proto::MAXV)
            return -1.0;
        return st.view_last_rx_age[v];
    }
    bool sxBusy() override
    {
        s2r::Stats st;
        return s2r::x0_stats(st) && st.sx_busy;
    }
    bool lsholdBusy() override
    {
        return s2m_lshold_busy();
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
    bool linkSelf(s2r::link::Ident &out) override
    {
        out = s2r::x0_link_self();
        return true;
    }
    bool linkPeer(int v, s2r::link::PeerLink &out) override
    {
        return s2r::x0_peer_link(v, out);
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
    std::string overlayPakSig() override
    {
        return x0::in::overlay_pak_sig();
    }
    std::string binMods() override
    {
        return mod_bin_list();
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

    static Ref emissionMgrRef()
    {
        for (const Ref &r : x0::all_of(L"EmissionManager", 0.5))
        {
            if (!r)
                continue;
            const std::string nm = x0::obj_name(r);
            if (nm.rfind("Default__", 0) == 0)
                continue;
            return r;
        }
        return {};
    }

    static bool readEmRawSeh(uintptr_t addr, uint8_t &rawOn, uint8_t &rawPaused, float &start, float &end) noexcept
    {
        __try
        {
            std::memcpy(&end, reinterpret_cast<const void *>(addr + s2n::off::kEmEnd), sizeof(end));
            std::memcpy(&start, reinterpret_cast<const void *>(addr + s2n::off::kEmStart), sizeof(start));
            std::memcpy(&rawOn, reinterpret_cast<const void *>(addr + s2n::off::kEmOn), sizeof(rawOn));
            std::memcpy(&rawPaused, reinterpret_cast<const void *>(addr + s2n::off::kEmPaused), sizeof(rawPaused));
            return true;
        }
        __except (NOLA_SEH_FILTER("session.em_read"))
        {
            return false;
        }
    }

    static bool writeEmTimesSeh(uintptr_t addr, float newStart, float newEnd) noexcept
    {
        __try
        {
            std::memcpy(reinterpret_cast<void *>(addr + s2n::off::kEmStart), &newStart, sizeof(newStart));
            std::memcpy(reinterpret_cast<void *>(addr + s2n::off::kEmEnd), &newEnd, sizeof(newEnd));
            return true;
        }
        __except (NOLA_SEH_FILTER("session.em_shift"))
        {
            return false;
        }
    }

    bool emRead(double gs, EmSnap &out) override
    {
        out = EmSnap{};
        const int apiOn = emissionActive();
        if (apiOn < 0)
            return false;
        const Ref mgr = emissionMgrRef();
        if (!mgr || mgr.address() < 0x10000)
            return false;
        uint8_t rawOn = 0;
        uint8_t rawPaused = 0;
        float start = 0.0f;
        float end = 0.0f;
        if (!readEmRawSeh(static_cast<uintptr_t>(mgr.address()), rawOn, rawPaused, start, end))
            return false;
        out.ok = true;
        out.on = rawOn != 0;
        out.paused = rawPaused != 0;
        if (apiOn == 0)
        {
            // When OFF, validate only the active flag; prior emission timestamps remain in start/end.
            if (rawOn != 0)
                out.drift = true;
            return true;
        }
        if (rawOn == 0 || !std::isfinite(gs) || !std::isfinite(start) || !std::isfinite(end))
        {
            out.drift = true;
            return true;
        }
        const double since = gs - static_cast<double>(start);
        const double dur = static_cast<double>(end) - static_cast<double>(start);
        if (start < gs - 3600.0 || start > gs + 60.0 || since < 0.0 || since > 3600.0 || dur <= 0.0 || dur > 3600.0)
        {
            out.drift = true;
            return true;
        }
        out.start = static_cast<double>(start);
        out.end = static_cast<double>(end);
        out.since = since;
        return true;
    }

    bool emShift(double gs, double deltaS, EmSnap &out) override
    {
        if (!std::isfinite(deltaS))
            return false;
        if (!emRead(gs, out) || !out.ok || out.drift || !out.on || out.paused)
            return false;
        const Ref mgr = emissionMgrRef();
        if (!mgr || mgr.address() < 0x10000)
            return false;
        const double clamped = std::clamp(deltaS, -120.0, 120.0);
        const float newStart = static_cast<float>(out.start + clamped);
        const float newEnd = static_cast<float>(out.end + clamped);
        if (!std::isfinite(newStart) || !std::isfinite(newEnd) || newEnd <= newStart || newEnd - newStart > 3600.0f)
            return false;
        if (!writeEmTimesSeh(static_cast<uintptr_t>(mgr.address()), newStart, newEnd))
            return false;
        return emRead(gs, out);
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
    bool applyWeirdFlowerWakeEffect() override
    {
        Ref p = ioRef();
        if (!p || !s2x_isn::ready())
            return false;
        uint32_t eqIds[17] = {};
        if (!s2x_isn::eq_uids(static_cast<uintptr_t>(p.address()), eqIds))
            return false;
        // Equipped artifact slots only (1..16 of the native equip array); the backpack container is a separate list, so
        // a flower carried but not worn correctly does not grant the wake bloom.
        int slot = 0;
        for (int s = 1; s <= 16; ++s)
        {
            const uint32_t uid = eqIds[s];
            if (uid == 0 || uid >= 0xfffffff0u)
                continue;
            s2x_is::IState st;
            if (s2x_isn::capture(uid, st) && st.sid == "AArtifactWeirdFlower")
            {
                slot = s;
                break;
            }
        }
        if (!slot)
            return false;
        // Apply the prototype's WakeUpEffectSIDs[0]. Never remove first: FlairDistanceModifierEffect is bIsPermanent
        // with DuplicationType=KeepOld, so a repeat apply is a no-op that keeps the engine-owned instance (and its
        // item-driven 7200 s EffectsDuration expiry) instead of orphaning it into a permanent buff.
        Ref rk = x0::first_of(L"CustomConsoleManagerRK");
        if (!rk)
        {
            x0::log(x0::LogLevel::Debug, "session.sleep_wf ok=0 slot=" + std::to_string(slot) + " why=no_console_mgr");
            return false;
        }
        x0::Call c(rk, L"XApplyEffectOnPlayer");
        c.s(L"EffectPrototypeSID", L"FlairDistanceModifierEffect");
        const bool ok = c.run();
        x0::log(x0::LogLevel::Debug, "session.sleep_wf ok=" + std::to_string(ok ? 1 : 0) +
                                         " slot=" + std::to_string(slot) + " sid=FlairDistanceModifierEffect");
        return ok;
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
    std::string customName() override;
    std::string steamName() override
    {
        return s2r::steam_persona_name();
    }
    std::string nameSeed() override;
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
        return nola::x0_util::pc_cinematic_locked(ch, pc);
    }
};

XEnv g_env;
std::unique_ptr<Session> g_session;

struct CustomNameCache
{
    std::mutex mu;
    bool loaded = false;
    bool existed = false;
    uint64_t stamp = 0;
    uint32_t size = 0;
    double nextAt = -1e9;
    std::string name;
};
CustomNameCache &custom_name_cache()
{
    static CustomNameCache c;
    return c;
}

std::string machine_name_seed()
{
    static std::string seed = [] {
        wchar_t buf[256]{};
        DWORD n = GetEnvironmentVariableW(L"COMPUTERNAME", buf, (DWORD)(sizeof buf / sizeof buf[0]));
        if (n == 0 || n >= sizeof buf / sizeof buf[0])
            return std::string();
        return nola::utf::w2u(std::wstring_view(buf, n));
    }();
    return seed;
}

std::string read_custom_name_cached(bool force)
{
    CustomNameCache &c = custom_name_cache();
    std::lock_guard<std::mutex> lk(c.mu);
    const double now = x0::now();
    if (!force && c.loaded && now < c.nextAt)
        return c.name;
    c.nextAt = now + 2.0;
    const std::wstring path = x0::bridge_file(L"nola_name.txt");
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) &&
                        !(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    const uint64_t stamp =
        exists ? ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime : 0;
    const uint32_t size = exists ? fad.nFileSizeLow : 0;
    if (!force && c.loaded && exists == c.existed && (!exists || (stamp == c.stamp && size == c.size)))
        return c.name;
    c.existed = exists;
    c.stamp = stamp;
    c.size = size;
    c.loaded = true;
    if (!exists)
    {
        c.name.clear();
        return c.name;
    }
    std::string raw;
    if (!x0::read_text(path, raw))
        return c.name;
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
        (unsigned char)raw[2] == 0xBF)
        raw.erase(0, 3);
    c.name = sanitize_player_name(raw, 48);
    return c.name;
}

std::string XEnv::customName()
{
    return read_custom_name_cached(false);
}

std::string XEnv::nameSeed()
{
    return machine_name_seed();
}
} // namespace

namespace s2m_session
{
std::string local_name()
{
    if (g_session)
        return g_session->localName();
    std::string c = s2m::sanitize_player_name(read_custom_name_cached(false), 48);
    if (!c.empty())
        return c;
    std::string s = s2m::sanitize_player_name(s2r::steam_persona_name(), 48);
    if (!s.empty())
        return s;
    return s2m::default_player_name(x0::my_pid(), machine_name_seed());
}

std::string local_name_source()
{
    if (g_session)
        return g_session->localNameSource();
    if (!s2m::sanitize_player_name(read_custom_name_cached(false), 48).empty())
        return "custom";
    if (!s2m::sanitize_player_name(s2r::steam_persona_name(), 48).empty())
        return "steam";
    return "default";
}

std::string custom_name()
{
    return read_custom_name_cached(false);
}

void reload_custom_name()
{
    read_custom_name_cached(true);
}

std::string peer_name(int view)
{
    return g_session ? g_session->peerName(view) : std::string();
}

std::string mod_status()
{
    if (g_session)
        return g_session->modStatus();
    const std::string mine = mod_manifest();
    const std::string pak = x0::in::overlay_pak_sig();
    const std::string bins = mod_bin_list();
    const bool strict = x0::fi("modstrict", 0) == 1;
    return "NOLA mods:\n  manifest: " + (mine.empty() ? std::string("scanning/none") : mine) +
           " modstrict=" + (strict ? "1" : "0") + " pak_sig=" + (pak.empty() ? std::string("none") : pak) +
           " bin_mods=" + (bins.empty() ? std::string("none") : bins) + "\n  peers: session_inactive";
}
} // namespace s2m_session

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

// #SD state digest. The wire value is refreshed every 10 s and compared against the last #SD each peer view sent.
// A peer that is loading, reloading or not yet settled reports "0", which suppresses comparison.
struct DigestSync
{
    static constexpr double kPeriod = 10.0;
    s2m::digest::Settle settle;
    s2m::digest::Tracker trk[s2r::proto::MAXV];
    s2m::digest::FrGate fr[s2r::proto::MAXV];
    std::string wire = "0";
    double refreshAt = -1e9;
    bool wasHost = false;
};

bool digest_base_ready()
{
    uintptr_t pawn = 0;
    return g_env.ioPawn(pawn) && !s2m_lshold_busy() && !s2m_vault::restore_suppress_active();
}

s2m::digest::Digest digest_local(bool ready)
{
    s2m::digest::Digest d;
    d.ready = ready;
    if (!ready)
        return d;
    d.tk = s2m_items::digest_taken();
    d.dr = s2m_items::digest_drops();
    d.q = s2m_quest::digest_applied();
    d.wd = s2m::world_digest();
    d.np = x0::is_host() ? s2n_nat::host_digest_uids() : s2n_nat::client_digest_uids();
    return d;
}

void digest_tick(DigestSync &dg, double now)
{
    const bool host = x0::is_host();
    if (host != dg.wasHost)
    {
        dg.wasHost = host;
        for (auto &t : dg.trk)
            t.reset();
        dg.settle.reset();
    }
    const bool settled = dg.settle.update(digest_base_ready(), now);
    if (!settled)
        dg.wire = "0";
    if (now - dg.refreshAt < DigestSync::kPeriod)
        return;
    dg.refreshAt = now;
    const s2m::digest::Digest local = digest_local(settled);
    dg.wire = s2m::digest::encode(local);
    const int views = std::min(x0::views(), s2r::proto::MAXV);
    for (int v = 0; v < views; ++v)
    {
        // A loading, pawnless or not-yet-up peer caches a stale #SD: skip it and restart its streaks.
        if (!s2m::digest::view_comparable(x0::peer(v).state == x0::Peer::up, x0::peer(v).live, x0::peer_in_world(v),
                                          x0::peer_loading(v)))
        {
            dg.trk[v].reset();
            continue;
        }
        std::string raw;
        s2m::digest::Digest remote;
        if (x0::rpart("SD", raw, v))
            s2m::digest::decode(raw, remote);
        for (const s2m::digest::Event &ev : dg.trk[v].observe(local, remote, now))
        {
            const char *fam = s2m::digest::kFamNames[ev.fam];
            // npc is not symmetric: the host set is the union over peers while the client holds in-bubble copies only.
            const bool symmetric = ev.fam != s2m::digest::kNpc;
            x0::logf(symmetric ? x0::LogLevel::Warn : x0::LogLevel::Debug,
                     "sync.digest_mismatch view=%d fam=%s loc=%016llx rem=%016llx streak=%u", v, fam,
                     static_cast<unsigned long long>(ev.local), static_cast<unsigned long long>(ev.remote),
                     static_cast<unsigned>(ev.streak));
            if (symmetric && dg.fr[v].allow(ev.fam, now))
                x0::fr_trigger(std::string("digest_mismatch_") + fam);
        }
    }
}
} // namespace

X0_MODULE(session)
{
    g_session = session_create(g_env);
    nola::time::bind({time_local, time_peer, time_peer_view});
    Session *s = g_session.get();
    auto dg = std::make_shared<DigestSync>();
    x0::every(x0::Mod::session, "sdigest1000", x0::Rate::t1000, [dg] {
        if (x0::port(x0::Mod::session))
            digest_tick(*dg, x0::now());
    });
    x0::on_view_session(x0::Mod::session, [dg](int v, const x0::Peer &) {
        if (v >= 0 && v < s2r::proto::MAXV)
            dg->trk[v].reset();
        dg->settle.reset();
    });
    x0::every(x0::Mod::session, "session100", x0::Rate::t100, [s] {
        uintptr_t pawn = 0;
        x0::set_local_in_world(g_env.ioPawn(pawn) && !s2m_lshold_busy());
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
    x0::own_tag(x0::Mod::session, "NM", [s] { return s->outName(); });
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
    x0::own_tag(x0::Mod::session, "SD", [dg] { return dg->wire; });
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
