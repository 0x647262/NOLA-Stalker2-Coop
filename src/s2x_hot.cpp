#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include <DynamicOutput/DynamicOutput.hpp>
#include <LuaMadeSimple/LuaMadeSimple.hpp>
#include <Mod/CppUserModBase.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <atomic>
#include <set>

#include "nola_perf.h"
#include "nola_utf.h"
#include "s2m_damage.h"
#include "s2r_steam.h"
#include "s2r_x0.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot.h"
#include "s2x_hot_logic.h"

using namespace RC;
using namespace RC::Unreal;

namespace s2r
{
void x0_notify_reloading();
} // namespace s2r

namespace x0::hot
{
namespace
{
bool g_down = false;
std::mutex g_capMu;
std::vector<std::function<void(HotSessionHandoff &)>> g_capturers;

std::string w2u_hot(const std::wstring &w)
{
    return nola::utf::w2u(w);
}
using nola::lf_q;
void say(x0::LogLevel lvl, std::string_view s)
{
    x0::log(lvl, s);
}
void say(std::string_view s)
{
    x0::log(x0::LogLevel::Info, s);
}

bool alive(const Reg::Ufn &u)
{
    if (!u.f || u.idx < 0)
        return false;
    try
    {
        FUObjectItem *it = FUObjectArray::IndexToObject(u.idx);
        return it && x0::hot::logic::slot_matches(it->GetUObject(), static_cast<UObject *>(u.f), u.idx);
    }
    catch (...)
    {
        return false;
    }
}
} // namespace

std::pair<int, int> ufn(UFunction *f, std::pair<int, int> ids)
{
    int32_t idx = f ? f->GetInternalIndex() : -1;
    std::lock_guard<std::mutex> g(reg().mu);
    reg().ufns.push_back({f, ids, idx});
    return ids;
}

int shutdown_all()
{
    if (g_down)
        return 0;
    g_down = true;
    nola::perf::Waterfall wf;
    wf.begin("hot_shutdown");
    int n = 0;
    int errs = 0;
    try
    {
        s2m_items_hot_flush();
        s2m_quest_hot_flush();
        ++n;
    }
    catch (...)
    {
        ++errs;
        say(x0::LogLevel::Error, "hot.shutdown_err step=items_q_flush err=exception");
    }
    wf.mark("items_q_flush");
    HotSessionHandoff handoffState;
    try
    {
        std::vector<std::function<void(HotSessionHandoff &)>> caps;
        {
            std::lock_guard<std::mutex> g(g_capMu);
            caps = g_capturers;
        }
        const HotSessionHandoff &prev = handoff::take();
        const long long ng = logic::cur_gen() + 1;
        handoffState.target_gen = ng;
        handoffState.hot_epoch = std::max<uint32_t>(prev.hot_epoch + 1, static_cast<uint32_t>(ng));
        handoffState.bridge_on = x0::bridge_on();
        for (const auto &cap : caps)
            cap(handoffState);
        if (!handoffState.shadow_path.empty())
            handoffState.shadow_epoch = handoffState.hot_epoch;
        if (handoffState.active)
            s2r::x0_notify_reloading();
        std::string encoded = handoff::serialize(handoffState);
        SetEnvironmentVariableA("NOLA_HOT_HANDOFF", encoded.c_str());
        say("hot.handoff_save active=" + std::to_string(handoffState.active ? 1 : 0) +
            " role=" + (handoffState.role.empty() ? "-" : handoffState.role) + " world=" +
            std::to_string(handoffState.world_loaded ? 1 : 0) + " epoch=" + std::to_string(handoffState.hot_epoch) +
            " lobby=" + std::to_string(static_cast<unsigned long long>(handoffState.steam_lobby)));
        ++n;
    }
    catch (...)
    {
        ++errs;
        say(x0::LogLevel::Error, "hot.shutdown_err step=handoff_save err=exception");
    }
    wf.mark("handoff");
    try
    {
        s2r::x0_stop();
        ++n;
    }
    catch (...)
    {
        ++errs;
        say(x0::LogLevel::Error, "hot.shutdown_err step=x0_stop err=exception");
    }
    wf.mark("net");
    try
    {
        if (handoffState.active || handoffState.steam_lobby != 0)
            s2r::steam_stop_hot_keep_lobby();
        else
            s2r::steam_stop_exit();
        ++n;
    }
    catch (...)
    {
        ++errs;
        say(x0::LogLevel::Error, "hot.shutdown_err step=steam_stop err=exception");
    }
    wf.mark("steam");
    try
    {
        s2m_downview_unload();
        ++n;
    }
    catch (...)
    {
        ++errs;
        say(x0::LogLevel::Error, "hot.shutdown_err step=downview_unload err=exception");
    }
    wf.mark("downview");
    std::vector<std::function<void()>> d;
    std::vector<uint64_t> c;
    std::vector<Reg::Ufn> u;
    std::vector<DetourHandle *> h;
    {
        std::lock_guard<std::mutex> g(reg().mu);
        d = reg().downs;
        c = reg().cbs;
        u = reg().ufns;
        h = reg().dets;
    }
    for (auto it = d.rbegin(); it != d.rend(); ++it)
    {
        try
        {
            (*it)();
            ++n;
        }
        catch (...)
        {
            ++errs;
        }
    }
    wf.mark("on_shutdown");
    for (uint64_t id : c)
        if (Unreal::Hook::UnregisterCallback(id))
            ++n;
    int gone = 0;
    for (auto &r : u)
    {
        if (!alive(r))
        {
            ++gone;
            continue;
        }
        try
        {
            UObjectGlobals::UnregisterHook(r.f, r.ids);
            ++n;
        }
        catch (...)
        {
            ++errs;
        }
    }
    wf.mark("cbs");
    if (gone)
        say(x0::LogLevel::Warn, "hot.shutdown_gc count=" + std::to_string(gone));
    if (errs)
        say(x0::LogLevel::Error, "hot.shutdown_err count=" + std::to_string(errs));
    for (auto it = h.rbegin(); it != h.rend(); ++it)
        if ((*it)->is_hooked() && (*it)->unhook_safe())
            ++n;
    say(wf.finish("detours"));
    return n;
}

namespace
{
using StartFn = RC::CppUserModBase *(*)();
using UninstFn = void (*)(RC::CppUserModBase *);
using DownFn = int (*)();

struct LuaRec
{
    std::wstring name;
    LuaMadeSimple::Lua *lua;
    LuaMadeSimple::Lua *main;
    LuaMadeSimple::Lua *async;
    LuaMadeSimple::Lua *hook = nullptr;
};

std::atomic<bool> g_hold{false};
std::mutex g_pm;
std::set<lua_State *> g_parked;

void park_hook(lua_State *L, lua_Debug *)
{
    if (!g_hold.load())
        return;
    {
        std::lock_guard<std::mutex> g(g_pm);
        g_parked.insert(L);
    }
    for (int i = 0; i < 3000 && g_hold.load(); ++i)
        Sleep(1);
    std::lock_guard<std::mutex> g(g_pm);
    g_parked.erase(L);
}

bool async_quiet(lua_State *L)
{
    {
        std::lock_guard<std::mutex> g(g_pm);
        if (g_parked.count(L))
            return true;
    }
    lua_Debug ar{};
    return lua_getstack(L, 0, &ar) == 0;
}

void uninst_self(RC::CppUserModBase *m)
{
    delete m;
}
int down_self()
{
    return shutdown_all();
}

std::wstring self_dir()
{
    HMODULE m = nullptr;
    wchar_t b[2048] = {};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&self_dir), &m) ||
        !m)
        return {};
    DWORD n = GetModuleFileNameW(m, b, 2048);
    if (n == 0 || n >= 2048)
        return {};
    std::wstring p(b, n);
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s + 1);
}

bool file_stamp(const std::wstring &p, uint64_t &mtime, uint32_t &size)
{
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &attr) ||
        (attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return false;
    mtime = (static_cast<uint64_t>(attr.ftLastWriteTime.dwHighDateTime) << 32) | attr.ftLastWriteTime.dwLowDateTime;
    size = attr.nFileSizeLow;
    return true;
}

bool read_small(const std::wstring &p, std::string &out)
{
    out.clear();
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    char b[512];
    DWORD r = 0;
    const BOOL ok = ReadFile(h, b, sizeof b, &r, nullptr);
    if (ok && r > 0)
        out.assign(b, r);
    CloseHandle(h);
    return ok != FALSE;
}

std::vector<std::wstring> stale_copies(const std::wstring &dir)
{
    std::vector<std::wstring> o;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"hot_*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return o;
    do
        if (logic::is_copy_name(fd.cFileName))
            o.push_back(fd.cFileName);
    while (FindNextFileW(h, &fd));
    FindClose(h);
    return o;
}

class Stub : public RC::CppUserModBase
{
  public:
    explicit Stub(RC::CppUserModBase *inner) : cur_(inner)
    {
        ModName = inner->ModName;
        ModVersion = inner->ModVersion;
        ModDescription = inner->ModDescription;
        ModAuthors = inner->ModAuthors;
        dir_ = self_dir();
        hot_ = x0::bridge_dir() + L"hot\\";
        go_ = hot_ + L"go";
        nextDll_ = hot_ + L"next.dll";
        hasGo_ = file_stamp(go_, goMtime_, goSize_);
        if (hasGo_)
        {
            std::string raw;
            if (read_small(go_, raw))
                token_ = logic::trim(raw);
            else
                hasGo_ = false;
        }
        std::vector<std::wstring> old = stale_copies(dir_);
        int del = 0;
        for (auto &f : old)
            if (DeleteFileW((dir_ + f).c_str()))
                ++del;
        say("hot.stub_init gen=0 trigger=" + lf_q(w2u_hot(go_)) + " payload=" + lf_q(w2u_hot(nextDll_)) +
            " stale_removed=" + std::to_string(del));
        g_stub = this;
    }

    ~Stub() override
    {
        g_stub = nullptr;
        if (cur_ && uninst_)
            uninst_(cur_);
        cur_ = nullptr;
    }

    auto on_update() -> void override
    {
        if (cur_)
            cur_->on_update();
    }

    auto on_unreal_init() -> void override
    {
        unreal_ = true;
        if (cur_)
            cur_->on_unreal_init();
        Unreal::Hook::RegisterEngineTickPreCallback(
            [](Unreal::Hook::TCallbackIterationData<void> &, Unreal::UEngine *, float, bool) {
                if (g_stub)
                    g_stub->poll();
            },
            {false, false, STR("NolaNative"), STR("hotstub")});
    }

    auto on_program_start() -> void override
    {
        if (cur_)
            cur_->on_program_start();
    }

    auto on_dll_load(StringViewType dll_name) -> void override
    {
        if (cur_)
            cur_->on_dll_load(dll_name);
    }

    auto on_cpp_mods_loaded() -> void override
    {
        if (cur_)
            cur_->on_cpp_mods_loaded();
    }

    auto on_lua_start(StringViewType mod_name, LuaMadeSimple::Lua &lua, LuaMadeSimple::Lua &main_lua,
                      LuaMadeSimple::Lua &async_lua, LuaMadeSimple::Lua *hook_lua) -> void override
    {
        {
            std::lock_guard<std::mutex> g(lmu_);
            luas_.push_back({std::wstring(mod_name), &lua, &main_lua, &async_lua, hook_lua});
        }
        if (cur_)
            cur_->on_lua_start(mod_name, lua, main_lua, async_lua, hook_lua);
    }

    auto on_lua_stop(StringViewType mod_name, LuaMadeSimple::Lua &lua, LuaMadeSimple::Lua &main_lua,
                     LuaMadeSimple::Lua &async_lua, LuaMadeSimple::Lua *hook_lua) -> void override
    {
        {
            std::lock_guard<std::mutex> g(lmu_);
            luas_.erase(std::remove_if(luas_.begin(), luas_.end(), [&](const LuaRec &r) { return r.lua == &lua; }),
                        luas_.end());
        }
        if (cur_)
            cur_->on_lua_stop(mod_name, lua, main_lua, async_lua, hook_lua);
    }

    void poll()
    {
        const auto t = std::chrono::steady_clock::now();
        if (t < next_)
            return;
        next_ = t + std::chrono::milliseconds(500);
        if (luaPend_ && cur_)
            replay_lua();
        uint64_t mt = 0;
        uint32_t sz = 0;
        if (!file_stamp(go_, mt, sz))
        {
            hasGo_ = false;
            return;
        }
        if (hasGo_ && mt == goMtime_ && sz == goSize_)
            return;
        std::string raw;
        const bool ok = read_small(go_, raw);
        if (!ok && sz != 0)
            return;
        hasGo_ = true;
        goMtime_ = mt;
        goSize_ = sz;
        std::string tok = logic::trim(raw);
        if (tok.empty() || tok == token_)
            return;
        token_ = tok;
        reload(tok);
    }

  private:
    static inline Stub *g_stub = nullptr;

    void reload(const std::string &tok)
    {
        auto t0 = std::chrono::steady_clock::now();
        int ng = gen_ + 1;
        std::wstring dst = dir_ + logic::copy_name(GetCurrentProcessId(), ng);
        const std::wstring &src = nextDll_;
        if (!CopyFileW(src.c_str(), dst.c_str(), FALSE))
        {
            say(x0::LogLevel::Error,
                "hot.reload ok=0 token=" + tok + " err=copy_failed winerr=" + std::to_string(GetLastError()) +
                    " gen=" + std::to_string(gen_) + " src=" + lf_q(w2u_hot(src)) + " dst=" + lf_q(w2u_hot(dst)));
            return;
        }
        HMODULE m = LoadLibraryW(dst.c_str());
        if (!m)
        {
            say(x0::LogLevel::Error, "hot.reload ok=0 token=" + tok + " err=load_library winerr=" +
                                         std::to_string(GetLastError()) + " gen=" + std::to_string(gen_));
            DeleteFileW(dst.c_str());
            return;
        }
        auto start = reinterpret_cast<StartFn>(reinterpret_cast<void *>(GetProcAddress(m, "nola_hot_start")));
        auto uninst = reinterpret_cast<UninstFn>(reinterpret_cast<void *>(GetProcAddress(m, "uninstall_mod")));
        auto down = reinterpret_cast<DownFn>(reinterpret_cast<void *>(GetProcAddress(m, "nola_hot_shutdown")));
        if (!start || !uninst || !down)
        {
            say(x0::LogLevel::Error,
                "hot.reload ok=0 token=" + tok + " err=missing_exports gen=" + std::to_string(gen_));
            FreeLibrary(m);
            DeleteFileW(dst.c_str());
            return;
        }
        int undone = down_ ? down_() : 0;
        if (cur_ && uninst_)
            uninst_(cur_);
        cur_ = nullptr;
        auto t1 = std::chrono::steady_clock::now();
        SetEnvironmentVariableW(L"NOLA_HOT_GEN", std::to_wstring(ng).c_str());
        cur_ = start();
        uninst_ = uninst;
        down_ = down;
        mods_.push_back(m);
        gen_ = ng;
        if (unreal_ && cur_)
            cur_->on_unreal_init();
        luaPend_ = true;
        luaTries_ = 0;
        int nl = cur_ ? replay_lua() : -1;
        auto t2 = std::chrono::steady_clock::now();
        double ms_down = std::chrono::duration<double, std::milli>(t1 - t0).count();
        double ms_all = std::chrono::duration<double, std::milli>(t2 - t0).count();
        char b[256];
        std::snprintf(b, sizeof b,
                      "hot.reload ok=1 from_gen=%d to_gen=%d token=%s undone=%d lua_mods=%d deferred=%d total_ms=%.0f "
                      "down_ms=%.0f mapped=%d",
                      ng - 1, ng, tok.c_str(), undone, nl < 0 ? 0 : nl, nl < 0 ? 1 : 0, ms_all, ms_down, ng);
        say(b);
    }

    int replay_lua()
    {
        std::vector<LuaRec> recs;
        {
            std::lock_guard<std::mutex> g(lmu_);
            recs = luas_;
        }
        struct Prev
        {
            lua_State *L;
            lua_Hook h;
            int mask, count;
        };
        std::vector<Prev> prev;
        g_hold = true;
        for (auto &r : recs)
        {
            lua_State *L = r.async->get_lua_state();
            prev.push_back({L, lua_gethook(L), lua_gethookmask(L), lua_gethookcount(L)});
            lua_sethook(L, &park_hook, LUA_MASKCOUNT, 1);
        }
        bool quiet = false;
        for (int i = 0; i < 50 && !quiet; ++i)
        {
            quiet = true;
            for (auto &p : prev)
                if (!async_quiet(p.L))
                    quiet = false;
            if (!quiet)
                Sleep(1);
        }
        if (quiet)
        {
            for (auto &r : recs)
                cur_->on_lua_start(r.name, *r.lua, *r.main, *r.async, r.hook);
        }
        for (auto &p : prev)
            lua_sethook(p.L, p.h, p.mask, p.count);
        g_hold = false;
        if (!quiet)
        {
            if (++luaTries_ % 10 == 1)
                say("hot.lua_wait tries=" + std::to_string(luaTries_) + " why=async_busy");
            return -1;
        }
        luaPend_ = false;
        if (luaTries_ > 0)
            say("hot.lua_done tries=" + std::to_string(luaTries_) + " mods=" + std::to_string(recs.size()));
        return (int)recs.size();
    }

    RC::CppUserModBase *cur_ = nullptr;
    UninstFn uninst_ = &uninst_self;
    DownFn down_ = &down_self;
    std::vector<HMODULE> mods_;
    std::vector<LuaRec> luas_;
    std::mutex lmu_;
    bool luaPend_ = false;
    int luaTries_ = 0;
    std::wstring dir_, hot_, go_, nextDll_;
    std::string token_;
    uint64_t goMtime_ = 0;
    uint32_t goSize_ = 0;
    bool hasGo_ = false;
    std::chrono::steady_clock::time_point next_{};
    int gen_ = 0;
    bool unreal_ = false;
};
} // namespace

RC::CppUserModBase *wrap(RC::CppUserModBase *m)
{
    std::string flags;
    if (!x0::read_text(x0::bridge_file(L"flags.txt"), flags) || !logic::enabled(flags))
    {
        return m;
    }
    return new Stub(m);
}
namespace handoff
{
void register_capturer(std::function<void(HotSessionHandoff &)> fn)
{
    if (!fn)
        return;
    std::lock_guard<std::mutex> g(g_capMu);
    g_capturers.push_back(std::move(fn));
}

const HotSessionHandoff &take()
{
    static std::once_flag once;
    static HotSessionHandoff cached;
    std::call_once(once, [] {
        const long long cg = logic::cur_gen();
        std::string raw = logic::env_get("NOLA_HOT_HANDOFF");
        SetEnvironmentVariableA("NOLA_HOT_HANDOFF", nullptr);
        if (cg <= 0 || raw.empty())
        {
            x0::remove_file(x0::bridge_file(L"hot_shadow.bin"));
            return;
        }
        HotSessionHandoff parsed;
        if (deserialize(raw, parsed) && (parsed.target_gen == 0 || parsed.target_gen == cg))
            cached = std::move(parsed);
        else
            x0::remove_file(x0::bridge_file(L"hot_shadow.bin"));
    });
    return cached;
}

bool save_shadow_blob(HotSessionHandoff &h, const void *data, size_t len)
{
    const std::wstring path = x0::bridge_file(L"hot_shadow.bin");
    if (!data || len == 0)
    {
        h.shadow_path.clear();
        h.shadow_epoch = 0;
        x0::remove_file(path);
        return false;
    }
    const std::string_view bytes(static_cast<const char *>(data), len);
    if (!x0::write_bin(path, bytes, true))
        return false;
    h.shadow_path = w2u_hot(path);
    h.shadow_epoch = h.hot_epoch;
    return true;
}

bool take_shadow_blob(const HotSessionHandoff &h, std::vector<uint8_t> &out)
{
    out.clear();
    const std::wstring defPath = x0::bridge_file(L"hot_shadow.bin");
    const std::wstring path = h.shadow_path.empty() ? defPath : nola::utf::u2w(h.shadow_path);
    if (h.shadow_path.empty() || h.shadow_epoch == 0 || h.shadow_epoch != h.hot_epoch)
    {
        x0::remove_file(path);
        if (path != defPath)
            x0::remove_file(defPath);
        return false;
    }
    std::string bytes;
    const bool ok = x0::read_bin(path, bytes);
    x0::remove_file(path);
    if (path != defPath)
        x0::remove_file(defPath);
    if (!ok || bytes.empty())
        return false;
    out.assign(bytes.begin(), bytes.end());
    return true;
}
} // namespace handoff
} // namespace x0::hot

extern "C" __declspec(dllexport) int nola_hot_shutdown()
{
    return x0::hot::shutdown_all();
}
