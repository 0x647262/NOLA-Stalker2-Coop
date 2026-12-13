#include "nola_fastcdc.h"
#include "s2m_damage.h"
#include "s2m_loadscreen_logic.h"
#include "s2m_vault.h"
#include "s2m_vault_backup.h"
#include "s2m_vault_meta.h"
#include "s2m_oodle.h"
#include "s2m_quest.h"
#include "s2m_save.h"
#include "s2m_text.h"
#include "s2n_join_api.h"
#include "s2n_save_api.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot.h"
#include "s2x_hot_logic.h"
#include "s2x_hot_reg.h"
#include "s2x_istate.h"
#include "s2x_istate_nat.h"
#include "s2x_modbus.h"
#include "s2x_modsub.h"

#include <Windows.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace
{
int g_fails = 0;
void check(bool ok, const char *what)
{
    if (ok)
    {
        std::cout << "ok   " << what << "\n";
    }
    else
    {
        std::cout << "FAIL " << what << "\n";
        ++g_fails;
    }
}

struct StubEnv
{
    std::wstring bridgeDir;
    std::string saveApiDir;
    bool isHost = true;
    bool isClient = false;
    double nowS = 100.0;
    x0::Peer peers[x0::kMaxClients];
    std::unordered_map<std::string, int64_t> flagsI{{"hostinvsave", 1}, {"sharedstash", 0}, {"vaultmodsub", 0}};
    std::unordered_map<std::string, std::string> flagsS{{"coopsavedir", "SaveGamesNOLA"}};
    int loadBeginsN = 0;
    std::string loadGuid = "none";
    std::vector<std::string> dobjLive; // what the destructible tracker reports as broken

    std::function<void()> modInit;
    std::function<std::string(int)> vaProducer;
    std::function<std::string()> vbProducer;
    std::function<void(std::string_view, const x0::Snap &, int)> vbConsumer;
    std::function<void(std::string_view, const x0::Snap &)> vaConsumer;
    std::function<void()> vaultTick;
    std::function<void(const std::string &, const std::string &)> roleCb;
    std::vector<std::string> urgents;
    bool mockPawnReady = false;
    std::vector<s2x_is::Inst> mockPawnItems;
    bool stashOpen = false;
    bool containerLive = false;                 // s2x_isn::create/remove act on mockPawnItems
    std::unordered_set<std::string> rejectSids; // s2x_is::decSid refuses these
    std::function<void()> onRemove;
    std::function<std::string()> ssProducer;
    std::unordered_map<std::string, x0::CmdFn> cmds;
    std::function<void(std::string_view, const x0::Snap &)> ssConsumer;
    std::function<void(std::string_view, const x0::Snap &, int)> scConsumer;

    std::mutex hookMu;
    std::condition_variable hookCv;
    std::function<void(const std::wstring &, std::string_view)> writeHook;

    std::vector<uint32_t> mockEqIds;
    std::vector<std::tuple<std::string, long long, uint32_t>> createdItems;
    std::unordered_set<std::string> failCreateSids;
    std::function<std::string()> vsProducer;
    std::function<void(std::string_view, const x0::Snap &, int)> vsConsumer;
    std::vector<s2x_modsub::Entry> mockModSubCapture;
    std::unordered_set<std::string> profileClasses;           // classes is_profile_scope accepts
    std::unordered_map<std::string, std::string> profiles;    // "<ckey>|<class>" -> raw blob
    int profileStores = 0;                                    // profile_store calls
    std::unordered_map<std::string, uint64_t> hostCopyHashes; // class -> the host's own hash
    std::wstring saveFolder = L"SaveGamesNOLA\\Host";         // folder the game currently saves into
    int worldGen = 1;                                         // identity of the running world (0 = none)
    std::unordered_map<std::string, uint64_t> gameLoaded;     // class -> hash the game's own load set
    std::unordered_set<std::string> hostKnown;                // classes the host has reported hashes for
    uint64_t steamId = 0;                                     // local Steam account (0 = Steam layer not up)
    std::string eosPuid;                                      // local EOS product user id (empty = not up)
    std::vector<s2x_modsub::Entry> lastRestored;              // what restore_all received
    int modCaptureCalls = 0;
    bool modVerifyActive = false;
    bool modVerifyReady = false;
    int modVerifyTicks = 0;
    s2x_modsub::RestoreVerify::Act modVerifyNext = s2x_modsub::RestoreVerify::Act::none;
    std::vector<std::string> uiMsgs;
    bool oodleReady = false;
    std::function<bool(const std::string &, const std::string &, std::string &)> sxBuilder;
    int dobjRestoreCalls = 0;
    std::vector<std::string> lastDobjRestored;
    int questReloadCalls = 0;
    int itemsReloadCalls = 0;
    int lockReloadCalls = 0;
    std::string worldKv = "NKV\x01";
    std::unordered_map<int, std::string> playerKv;
    std::function<void(int, int, std::string_view)> hostRxPlayerKvCb;
    std::function<void(x0::hot::HotSessionHandoff &)> hotCapturer;
    x0::hot::HotSessionHandoff hotHandoff;
    std::vector<uint8_t> hotBlob;

    std::mutex logMu;
    std::vector<std::string> logs;
    std::wstring lastCallFn;
    float lastCallF = 0.0f;
    float mockRadiation = 0.0f;
    int forceSetRadCalls = 0;
    lsx::DoseGuard mockDose;
    int reanchorCalls = 0;
} G;

extern "C" void s2m_loadscreen_reanchor_dose()
{
    ++G.reanchorCalls;
    lsx::dose_reanchor(G.mockDose);
}

bool raw_read_all(const fs::path &p, std::string &out)
{
    out.clear();
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool raw_write_atomic(const fs::path &p, std::string_view text)
{
    std::error_code ec;
    if (!p.parent_path().empty())
        fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        if (!text.empty())
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out.good())
            return false;
    }
    fs::rename(tmp, p, ec);
    if (ec)
    {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// A client save file as the vault reads it: little-endian raw size, the (passthrough-coded) stream, a trailing CRC.
std::string make_sav(const std::string &raw)
{
    std::string f;
    const uint32_t n = static_cast<uint32_t>(raw.size());
    f.append(reinterpret_cast<const char *>(&n), 4);
    f += raw;
    f.append(4, '\0');
    return f;
}

// Stand-in for the save parser: "QUICK|a|b|c|d" holds the four quickslot SIDs.
bool test_quick_reader(const std::string &raw, std::array<std::string, 4> &out)
{
    if (raw.rfind("QUICK|", 0) != 0)
        return false;
    out = {};
    size_t at = 6;
    for (size_t i = 0; i < out.size() && at <= raw.size(); ++i)
    {
        const size_t e = raw.find('|', at);
        out[i] = raw.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (e == std::string::npos)
            break;
        at = e + 1;
    }
    return true;
}

bool set_file_mtime_unix_ms(const fs::path &p, uint64_t unixMs)
{
    constexpr uint64_t kFtEpoch = 116444736000000000ULL;
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const uint64_t ft = unixMs * 10000ULL + kFtEpoch;
    const FILETIME f{static_cast<DWORD>(ft & 0xFFFFFFFFULL), static_cast<DWORD>(ft >> 32)};
    const BOOL ok = SetFileTime(h, nullptr, nullptr, &f);
    CloseHandle(h);
    return ok != 0;
}

// Unix (1970) seconds of "now", the timebase the vault load stamp and .sav write times use. Save-watcher tests
// must hand host_on_save() times on this epoch, not synthetic logical-clock seconds.
double unix_now_s()
{
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    constexpr uint64_t kUnixEpochFiletime = 116444736000000000ULL;
    const uint64_t t = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return t <= kUnixEpochFiletime ? 0.0 : static_cast<double>(t - kUnixEpochFiletime) / 1e7;
}
} // namespace

// -----------------------------------------------------------------------------
// Stubs for s2m_vault.cpp dependencies
// -----------------------------------------------------------------------------
namespace x0
{
ModReg::ModReg(Mod, const char *id, void (*init)())
{
    if (id && std::string_view(id) == "vault")
        G.modInit = init;
}
double now()
{
    return G.nowS;
}
bool is_host()
{
    return G.isHost;
}
bool is_client()
{
    return G.isClient;
}
const std::wstring &bridge_dir()
{
    return G.bridgeDir;
}
bool log_enabled(LogLevel)
{
    return true;
}
void log(std::string_view text)
{
    std::lock_guard<std::mutex> lk(G.logMu);
    G.logs.emplace_back(text);
}
void log(LogLevel, std::string_view text)
{
    log(text);
}
void logf(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}
void logf(LogLevel, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}
void log_everyf(LogLevel, std::string_view, double, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}
int64_t fi(std::string_view key, int64_t def)
{
    auto it = G.flagsI.find(std::string(key));
    return it != G.flagsI.end() ? it->second : def;
}
std::string fs(std::string_view key, std::string_view def)
{
    auto it = G.flagsS.find(std::string(key));
    return it != G.flagsS.end() ? it->second : std::string(def);
}
int64_t Flag::i() const
{
    return fi(key_, defI_);
}
const Peer &peer()
{
    return G.peers[0];
}
const Peer &peer(int v)
{
    return G.peers[(v >= 0 && v < kMaxClients) ? v : 0];
}
int views()
{
    return 1;
}
bool hub()
{
    return true;
}
int view_pid(int v)
{
    return G.peers[(v >= 0 && v < kMaxClients) ? v : 0].pid;
}
int my_pid()
{
    return 1;
}
bool own_tag(Mod, std::string_view tag, Producer p)
{
    if (tag == "VB")
        G.vbProducer = std::move(p);
    else if (tag == "VS")
        G.vsProducer = std::move(p);
    else if (tag == "SS")
        G.ssProducer = std::move(p);
    return true;
}
bool own_tag_hub(Mod, std::string_view tag, ProducerV p)
{
    if (tag == "VA")
        G.vaProducer = std::move(p);
    return true;
}
void on_tag(Mod, std::string_view tag, Consumer c)
{
    if (tag == "VA")
        G.vaConsumer = std::move(c);
    else if (tag == "SS")
        G.ssConsumer = std::move(c);
}
void on_tag_view(Mod, std::string_view tag, ConsumerV c)
{
    if (tag == "VB")
        G.vbConsumer = std::move(c);
    else if (tag == "VS")
        G.vsConsumer = std::move(c);
    else if (tag == "SC")
        G.scConsumer = std::move(c);
}
int every(Mod, const char *name, Rate, std::function<void()> fn)
{
    if (name && std::string_view(name) == "vaultTick")
        G.vaultTick = std::move(fn);
    return 1;
}
void on_role(Mod, RoleCb cb)
{
    G.roleCb = std::move(cb);
}
void status(Mod, std::function<std::string()>)
{
}
void cmd(Mod, const char *name, CmdFn fn)
{
    G.cmds[name] = std::move(fn);
}
void io_urgent(const char *why)
{
    G.urgents.push_back(why ? why : "");
}
void screen_text_clear(std::string_view)
{
}
void ui_msg(std::string_view id, std::string_view, double)
{
    G.uiMsgs.emplace_back(id);
}
Ref first_of(const wchar_t *cls)
{
    if (cls && std::wstring_view(cls) == L"World" && G.worldGen > 0)
    {
        Ref r;
        r.raw = reinterpret_cast<void *>(0x3000 + 16 * static_cast<uintptr_t>(G.worldGen));
        return r;
    }
    if (G.mockPawnReady && cls && std::wstring_view(cls) == L"BP_Stalker2Character_C")
    {
        Ref r;
        r.raw = reinterpret_cast<void *>(0x1000);
        return r;
    }
    return {};
}
UObject *Ref::get() const
{
    return reinterpret_cast<UObject *>(raw);
}
template <> bool prop<Ref>(const Ref &, const char *, Ref &)
{
    return false;
}
Call::Call(const Ref &, const wchar_t *fn)
{
    G.lastCallFn = fn ? fn : L"";
    G.lastCallF = 0.0f;
}
Call::~Call()
{
}
Call &Call::i(const wchar_t *, int64_t)
{
    return *this;
}
Call &Call::f(const wchar_t *arg, float v)
{
    if (arg && std::wcscmp(arg, L"Radiation") == 0)
        G.lastCallF = v;
    return *this;
}
Call &Call::v(const wchar_t *, const Vec3 &)
{
    return *this;
}
Call &Call::r(const wchar_t *, const Rot &)
{
    return *this;
}
bool Call::run()
{
    if (G.lastCallFn == L"ForceSetRadiation")
    {
        G.mockRadiation = G.lastCallF;
        ++G.forceSetRadCalls;
        return true;
    }
    if (G.lastCallFn == L"GetRadiation")
        return true;
    return false;
}
float Call::rf(const wchar_t *) const
{
    if (G.lastCallFn == L"GetRadiation")
        return G.mockRadiation;
    return 0.0f;
}
bool Call::rr(Rot &, const wchar_t *) const
{
    return false;
}
bool call0(const Ref &, const wchar_t *)
{
    return false;
}
bool call_v(const Ref &, const wchar_t *, Vec3 &)
{
    return false;
}
double fd(std::string_view, double def)
{
    return def;
}
int64_t wall_ms()
{
    return static_cast<int64_t>(G.nowS * 1000.0);
}
const Snap &remote(int)
{
    static const Snap kEmpty{};
    return kEmpty;
}
bool rpart(std::string_view, std::string &out)
{
    out.clear();
    return false;
}
namespace hot::handoff
{
void register_capturer(std::function<void(HotSessionHandoff &)> fn)
{
    G.hotCapturer = std::move(fn);
}
const HotSessionHandoff &take()
{
    return G.hotHandoff;
}
bool save_shadow_blob(HotSessionHandoff &, const void *data, size_t len)
{
    const auto *p = static_cast<const uint8_t *>(data);
    G.hotBlob.assign(p, p + len);
    return !G.hotBlob.empty();
}
bool take_shadow_blob(const HotSessionHandoff &, std::vector<uint8_t> &out)
{
    if (G.hotBlob.empty())
        return false;
    out = std::move(G.hotBlob);
    G.hotBlob.clear();
    return true;
}
} // namespace hot::handoff
bool call_b(const Ref &, const wchar_t *fn, bool def)
{
    if (G.mockPawnReady && fn && std::wstring_view(fn) == L"IsAlive")
        return true;
    return def;
}
bool read_text(const std::wstring &path, std::string &out)
{
    std::string raw;
    if (!raw_read_all(path, raw))
        return false;
    out.clear();
    for (size_t i = 0; i < raw.size(); ++i)
    {
        if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n')
            continue;
        out.push_back(raw[i]);
    }
    return true;
}
bool write_text(const std::wstring &path, std::string_view text, bool)
{
    std::function<void(const std::wstring &, std::string_view)> hk;
    {
        std::lock_guard<std::mutex> lk(G.hookMu);
        hk = G.writeHook;
    }
    if (hk)
        hk(path, text);
    return raw_write_atomic(path, text);
}
} // namespace x0

namespace s2m_quest
{
bool is_quest_item(std::string_view)
{
    return false;
}
void role_changed()
{
    ++G.questReloadCalls;
}
} // namespace s2m_quest

namespace s2m_items
{
void roleChanged()
{
    ++G.itemsReloadCalls;
}
} // namespace s2m_items

namespace s2m_lock
{
void reload_ledger()
{
    ++G.lockReloadCalls;
}
} // namespace s2m_lock

namespace s2m_save
{
void vaultArchiveSave()
{
}
} // namespace s2m_save

namespace s2x_is
{
std::string encSid(const IState &st)
{
    return st.sid;
}
bool decSid(const std::string &s, IState &out, size_t)
{
    out = IState{};
    out.sid = s;
    return !out.sid.empty() && G.rejectSids.count(s) == 0;
}
} // namespace s2x_is

namespace s2x_isn
{
bool ready()
{
    return G.mockPawnReady;
}
uintptr_t pawnCtr(uint64_t a)
{
    return (G.mockPawnReady && a) ? 0x2000 : 0;
}
bool eq_uids(uintptr_t, uint32_t out[17])
{
    if (!G.mockPawnReady || G.mockEqIds.empty())
        return false;
    for (int i = 0; i < 17; ++i)
        out[i] = (i < (int)G.mockEqIds.size()) ? G.mockEqIds[i] : 0;
    return true;
}
bool is_quest_item(uint32_t)
{
    return false;
}
bool list(uintptr_t, bool, bool, std::vector<s2x_is::Inst> &out)
{
    if (!G.mockPawnReady)
        return false;
    out = G.mockPawnItems;
    return true;
}
bool capture(uint32_t uid, s2x_is::IState &out)
{
    for (const auto &it : G.mockPawnItems)
    {
        if (it.uid == uid)
        {
            out = it.st;
            return true;
        }
    }
    return false;
}
bool create(uintptr_t, const s2x_is::IState &st, long long n, uint32_t &uid)
{
    if (G.failCreateSids.count(st.sid) > 0)
        return false;
    uid = 9000 + static_cast<uint32_t>(G.createdItems.size());
    G.createdItems.emplace_back(st.sid, n, uid);
    if (G.containerLive)
    {
        s2x_is::Inst it;
        it.uid = uid;
        it.n = n;
        it.st = st;
        G.mockPawnItems.push_back(it);
    }
    return true;
}
bool remove(uintptr_t, uint32_t uid, long long n, long long &done)
{
    done = 0;
    if (G.onRemove)
        G.onRemove();
    if (!G.containerLive)
        return false;
    for (auto it = G.mockPawnItems.begin(); it != G.mockPawnItems.end(); ++it)
    {
        if (it->uid != uid)
            continue;
        done = std::min(n, it->n);
        G.mockPawnItems.erase(it);
        return true;
    }
    return false;
}
} // namespace s2x_isn

namespace x0::modsub
{
void init()
{
}
void arm_client_load_guard()
{
}
void disarm_client_load_guard()
{
}
bool capture_all(std::vector<Entry> &out)
{
    ++G.modCaptureCalls;
    out = G.mockModSubCapture;
    return !out.empty();
}
void restore_all(const std::vector<Entry> &saved)
{
    G.lastRestored = saved;
}
bool is_profile_scope(std::string_view cls)
{
    return G.profileClasses.count(std::string(cls)) != 0;
}
bool profile_blob(std::string_view ckey, std::string_view cls, std::string &out)
{
    auto it = G.profiles.find(std::string(ckey) + "|" + std::string(cls));
    if (it == G.profiles.end())
        return false;
    out = it->second;
    return true;
}
void profile_store(std::string_view ckey, std::string_view cls, std::string_view bytes)
{
    ++G.profileStores;
    G.profiles[std::string(ckey) + "|" + std::string(cls)] = std::string(bytes);
}
bool changed_by_game_load(std::string_view cls, uint64_t hash)
{
    auto it = G.gameLoaded.find(std::string(cls));
    return it != G.gameLoaded.end() && it->second == hash;
}
bool host_hashes_known(std::string_view cls)
{
    return G.hostKnown.count(std::string(cls)) != 0;
}
bool is_host_copy(std::string_view cls, uint64_t hash)
{
    auto it = G.hostCopyHashes.find(std::string(cls));
    return it != G.hostCopyHashes.end() && it->second == hash;
}
bool verify_active()
{
    return G.modVerifyActive;
}
RestoreVerify::Act verify_tick(bool ready)
{
    ++G.modVerifyTicks;
    G.modVerifyReady = ready;
    const auto act = G.modVerifyNext;
    G.modVerifyNext = RestoreVerify::Act::none;
    if (act != RestoreVerify::Act::none)
        G.modVerifyActive = false;
    return act;
}
} // namespace x0::modsub

namespace s2x_modbus
{
std::string export_world_kv()
{
    return G.worldKv.empty() ? std::string("NKV\x01", 4) : G.worldKv;
}
bool import_world_kv(std::string_view blob)
{
    if (blob.empty())
    {
        G.worldKv.assign("NKV\x01", 4);
        return true;
    }
    if (!is_kv_populated(blob))
        return false;
    G.worldKv.assign(blob.data(), blob.size());
    return true;
}
std::string export_player_kv(int owner_pid)
{
    const int eff = owner_pid < 0 ? x0::my_pid() : owner_pid;
    auto it = G.playerKv.find(eff);
    return (it == G.playerKv.end() || it->second.empty()) ? std::string("NKV\x01", 4) : it->second;
}
bool import_player_kv(int owner_pid, std::string_view blob)
{
    const int eff = owner_pid < 0 ? x0::my_pid() : owner_pid;
    if (blob.empty())
    {
        G.playerKv.erase(eff);
        return true;
    }
    if (!is_kv_populated(blob))
        return false;
    G.playerKv[eff].assign(blob.data(), blob.size());
    return true;
}
void on_host_rx_player_kv(std::function<void(int view, int sender_pid, std::string_view kv_blob)> cb)
{
    G.hostRxPlayerKvCb = std::move(cb);
}
} // namespace s2x_modbus

namespace s2m
{
std::vector<std::string> world_export_dobj_broken()
{
    return G.dobjLive;
}
void world_restore_dobj_broken(const std::vector<std::string> &v)
{
    ++G.dobjRestoreCalls;
    G.lastDobjRestored = v;
}
} // namespace s2m

namespace s2m_session
{
std::string mod_status()
{
    return {};
}
} // namespace s2m_session

namespace s2m_oodle
{
auto ready(std::string &) -> bool
{
    return G.oodleReady;
}
auto codec() -> s2m_wsplice::Codec
{
    s2m_wsplice::Codec c; // passthrough: enough to round-trip FastCDC literals in tests
    c.enc = [](const std::string &raw, std::string &stream, std::string &) {
        stream = raw;
        return true;
    };
    c.dec = [](const std::string &stream, uint32_t, std::string &raw, std::string &) {
        raw = stream;
        return true;
    };
    return c;
}
} // namespace s2m_oodle

namespace s2r
{
uint64_t steam_self_id()
{
    return G.steamId;
}
std::string eos_puid()
{
    return G.eosPuid;
}
using SxBuildFn = std::function<bool(const std::string &wid, const std::string &base_hguid, std::string &out_buf)>;
void x0_set_sx_ram_builder(SxBuildFn fn)
{
    G.sxBuilder = std::move(fn);
}
} // namespace s2r

extern "C"
{
    bool s2n_save_api_folder(std::wstring *out)
    {
        if (out)
            *out = G.saveFolder;
        return true;
    }
    bool s2n_hand_sid(char *out, int)
    {
        if (out)
            out[0] = '\0';
        return false;
    }
    bool s2n_save_api_info(std::string *dirOut, std::string *stampOut, std::string *platOut, std::string *newestOut)
    {
        if (G.saveApiDir.empty())
            return false;
        if (dirOut)
            *dirOut = G.saveApiDir;
        if (stampOut)
            *stampOut = "0";
        if (platOut)
            *platOut = "STEAM";
        if (newestOut)
            *newestOut = "";
        return true;
    }
    bool s2n_join_api_unequip(uint64_t, int, std::string *)
    {
        return false;
    }
    bool s2n_join_api_equip_uid(uint64_t, uint32_t, int, std::string *)
    {
        return false;
    }
    bool s2n_join_api_equip(uint64_t, const std::string *, int, std::string *)
    {
        return false;
    }
    bool s2m_items_open_stash(uintptr_t *ctr, uint64_t *w)
    {
        if (!G.stashOpen)
            return false;
        if (ctr)
            *ctr = 1;
        if (w)
            *w = 0;
        return true;
    }
    bool s2m_items_refresh_widget(uint64_t)
    {
        return false;
    }
    int s2m_load_begins(char *guid33)
    {
        if (guid33)
            std::snprintf(guid33, 33, "%s", G.loadGuid.c_str());
        return G.loadBeginsN;
    }
}

namespace
{
void reset_env(const fs::path &root)
{
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "bridge" / "vault", ec);
    G.bridgeDir = (root / "bridge").wstring() + L"\\";
    G.saveApiDir.clear();
    G.isHost = true;
    G.isClient = false;
    G.nowS = 100.0;
    G.loadBeginsN = 0;
    for (int i = 0; i < x0::kMaxClients; ++i)
        G.peers[i] = x0::Peer{};
    G.peers[0].state = x0::Peer::up;
    G.peers[0].live = true;
    G.peers[0].pid = 2;
    {
        std::lock_guard<std::mutex> lk(G.hookMu);
        G.writeHook = nullptr;
    }
    if (G.roleCb)
        G.roleCb("host", "host");
}

void send_vb(std::string_view msg, int view = 0)
{
    x0::Snap s;
    G.vbConsumer(msg, s, view);
}

void vault_clear_logs()
{
    std::lock_guard<std::mutex> lk(G.logMu);
    G.logs.clear();
}
int vault_log_count(const std::string &needle)
{
    std::lock_guard<std::mutex> lk(G.logMu);
    int n = 0;
    for (const auto &l : G.logs)
        if (l.find(needle) != std::string::npos)
            ++n;
    return n;
}
bool vault_log_has(const std::string &needle)
{
    return vault_log_count(needle) > 0;
}
// The number after `key` on the first log line containing `needle`; 0 when there is none.
uint64_t vault_log_u64(const std::string &needle, const std::string &key)
{
    std::lock_guard<std::mutex> lk(G.logMu);
    for (const auto &l : G.logs)
    {
        if (l.find(needle) == std::string::npos)
            continue;
        const size_t at = l.find(key);
        return at == std::string::npos ? 0 : std::strtoull(l.c_str() + at + key.size(), nullptr, 10);
    }
    return 0;
}
} // namespace

int main()
{
    const fs::path root = fs::temp_directory_path() / "nola_test_vault_timeline";
    std::error_code ec;
    fs::remove_all(root, ec);

    check(G.modInit != nullptr, "init: vault ModReg registered");

    // A client DLL reload: the old DLL kept the loaded host save's kh and stamp (VLK), the new DLL's init gets them
    // back so the quest event cursor does not reseed from zero. Only a client session adopts them.
    {
        const std::string genKey = x0::hot::logic::env_name("GEN");
        const std::string vlkKey = x0::hot::logic::env_name("VLK");
        const std::string savedGen = x0::hot::logic::env_get(genKey);
        const std::string savedVlk = x0::hot::logic::env_get(vlkKey);
        auto setGen = [&](const char *g) { ::SetEnvironmentVariableA(genKey.c_str(), g); };
        // The old DLL (generation 1) keeps "kh,gen"; the new DLL runs at generation 2.
        auto keepFromOldDll = [&] {
            setGen("1");
            x0::hot::logic::keep("VLK", "42,7");
            setGen("2");
        };
        G.isHost = false;
        G.isClient = true;
        keepFromOldDll();
        G.hotHandoff = x0::hot::HotSessionHandoff{};
        G.hotHandoff.active = true;
        G.hotHandoff.role = "host";
        G.modInit();
        check(s2m_vault::client_loaded_kh() == -1 && s2m_vault::client_loaded_gen() == 0 &&
                  !vault_log_has("vault.hot_restore"),
              "hot vlk: a handoff from a host session does not adopt a kept loaded kh");
        check(x0::hot::logic::env_get(vlkKey).empty(), "hot vlk: the kept value is consumed even when not adopted");
        keepFromOldDll();
        G.hotHandoff.role = "client";
        G.hotHandoff.active = false;
        G.modInit();
        check(s2m_vault::client_loaded_kh() == -1 && !vault_log_has("vault.hot_restore"),
              "hot vlk: no active handoff (a fresh launch) does not adopt a kept loaded kh");
        keepFromOldDll();
        G.hotHandoff.active = true;
        G.modInit();
        check(s2m_vault::client_loaded_kh() == 42 && s2m_vault::client_loaded_gen() == 7 &&
                  vault_log_has("vault.hot_restore act=loaded_kh kh=42 gen=7"),
              "hot vlk: an active client handoff restores the loaded host save kh and stamp");
        // The reload then resumes its client session with one role switch: that switch keeps the restored save.
        vault_clear_logs();
        G.roleCb("host", "client");
        check(s2m_vault::client_loaded_kh() == 42 && s2m_vault::client_loaded_gen() == 7 &&
                  vault_log_has("vault.hot_restore act=loaded_kh_kept kh=42"),
              "hot vlk: the reload's own role switch keeps the restored loaded kh and stamp");
        // A later switch is a real leave or join: the loaded save is forgotten.
        G.roleCb("host", "client");
        check(s2m_vault::client_loaded_kh() == -1 && s2m_vault::client_loaded_gen() == 0,
              "hot vlk: a second role switch resets the loaded kh");
        // Once the session's client tick has run, the next switch is real too.
        keepFromOldDll();
        G.modInit();
        check(s2m_vault::client_loaded_kh() == 42, "hot vlk: a re-armed restore sets the loaded kh again");
        G.vaultTick();
        vault_clear_logs();
        G.roleCb("host", "client");
        check(s2m_vault::client_loaded_kh() == -1 && !vault_log_has("loaded_kh_kept"),
              "hot vlk: a role switch after a client tick resets the loaded kh");
        // A malformed or negative stash leaves the loaded kh unknown.
        s2m_vault::client_note_loaded_kh(-1);
        setGen("1");
        x0::hot::logic::keep("VLK", "-1,3");
        setGen("2");
        vault_clear_logs();
        G.modInit();
        check(s2m_vault::client_loaded_kh() == -1 && !vault_log_has("vault.hot_restore"),
              "hot vlk: a negative kept kh is ignored");
        G.isHost = true;
        G.isClient = false;
        G.hotHandoff = x0::hot::HotSessionHandoff{};
        ::SetEnvironmentVariableA(genKey.c_str(), savedGen.empty() ? nullptr : savedGen.c_str());
        ::SetEnvironmentVariableA(vlkKey.c_str(), savedVlk.empty() ? nullptr : savedVlk.c_str());
        vault_clear_logs();
    }
    G.modInit();
    check(G.vaProducer && G.vbConsumer && G.vaultTick, "init: VA/VB/vaultTick wired");
    // -------------------------------------------------------------------------
    // Bridge world-ledger mirror into the Steam-Cloud NolaMeta directory
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        G.saveApiDir = (root / "saved").string();
        const fs::path metaDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        const fs::path bridge = root / "bridge";
        fs::create_directories(metaDir, ec);
        raw_write_atomic(bridge / "taken.txt", "loot_A\r\nloot_B\r\n");
        raw_write_atomic(bridge / "art_taken.txt", "art_A\r\n");

        s2m_vault::cloud_mirror_file_async(L"taken.txt");
        s2m_vault::cloud_mirror_file_async(L"art_taken.txt");
        s2m_vault::cloud_mirror_file_async(L"hosts.txt"); // not a mirrorable ledger name
        s2m_vault::vault_flush_sync();

        std::string mirrored;
        check(raw_read_all(metaDir / "taken.sav", mirrored) && mirrored == "loot_A\r\nloot_B\r\n",
              "mirror: taken.txt mirrors into NolaMeta\\taken.sav");
        check(raw_read_all(metaDir / "art_taken.sav", mirrored) && mirrored == "art_A\r\n",
              "mirror: art_taken.txt mirrors into NolaMeta\\art_taken.sav");
        check(!fs::exists(metaDir / "hosts.sav"), "mirror: unknown bridge names are not mirrored");

        // Restore direction: a mirror file whose bridge copy is gone lands back on boot.
        fs::remove(bridge / "taken.txt");
        s2m_vault::cloud_restore_on_boot();
        check(raw_read_all(bridge / "taken.txt", mirrored) && mirrored == "loot_A\r\nloot_B\r\n",
              "mirror: cloud_restore_on_boot restores a missing bridge ledger from NolaMeta");
    }

    // -------------------------------------------------------------------------
    // Legacy V1 loadout lives only inside the save envelope (NolaMeta\nola_<guid>.sav)
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        const std::string ckey = "peer1234";
        const std::string h10 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        const std::string h5 = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
        const fs::path metaDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        G.saveApiDir = (root / "saved").string();
        fs::create_directories(metaDir, ec);

        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };
        auto sawLog = [&](const std::string &needle) {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find(needle) != std::string::npos)
                    return true;
            return false;
        };
        // #VS I| carrying a full EnvPlayer (the wire form the Client emits).
        auto pushPlayer = [&](const std::string &cid, const std::string &who, uint64_t seq, const std::string &v1) {
            s2m_vault::meta::EnvPlayer ep;
            ep.ckey = who;
            ep.legacy_v1_payload = v1;
            std::vector<uint8_t> bin = s2m_vault::meta::encode_player_blob(ep);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            x0::Snap sn;
            G.vsConsumer("I|" + std::to_string(seq) + "|" + cid + "|" + who + "|0/1|" + b64, sn, 0);
        };
        uint64_t syncSeq = 0;
        auto peerSync = [&](const std::string &hguid, const std::string &who) {
            send_vb("P|" + std::to_string(++syncSeq) + "|" + hguid + "|" + who);
        };

        // 1. First join: no envelope record yet, so nothing is served.
        s2m_vault::host_on_load(h10);
        s2m_vault::host_set_timeline("campA", 10, false);
        std::string out, src;
        check(!s2m_vault::host_load_payload(h10, ckey, out, src) && src.empty(),
              "v1-loadout: first join has no envelope record to serve");

        // 2. The legacy S| upload merges into H.shadow and serves back exactly — with no sidecar files.
        const std::string gear10 = "V1|500|100;I|2|Medkit";
        send_vb("S|2|" + h10 + "|" + ckey + "|0/1|" + gear10);
        check(s2m_vault::host_load_payload(h10, ckey, out, src) && src == "exact" && out == gear10,
              "v1-loadout: the S| upload serves back as exact for the current save");
        check(s2m_vault::host_load_payload("latest", ckey, out, src) && src == "latest" && out == gear10,
              "v1-loadout: the same record serves as latest");
        s2m_vault::vault_flush_sync();
        check(!fs::exists(root / "bridge" / "vault" / (h10 + "_" + ckey + ".txt")) &&
                  !fs::exists(root / "bridge" / "vault" / ("latest_" + ckey + ".txt")) &&
                  !fs::exists(root / "bridge" / "vault" / ("meta_" + ckey + ".txt")) &&
                  !fs::exists(metaDir / ("vault_latest_" + ckey + ".sav")),
              "v1-loadout: no vault\\*.txt sidecar or mirrored vault_*.sav is written");

        // 3. The save envelope is the only store: saving now persists the loadout inside nola_<hguid>.sav.
        s2m_vault::host_on_enqueue_save(h10, nullptr, 0);
        const fs::path nolaSav = metaDir / ("nola_" + h10 + ".sav");
        for (int ms = 0; ms < 500 && !fs::exists(nolaSav); ms += 5)
            Sleep(5);
        std::string nolaBin;
        s2m_vault::meta::EnvEnvelope decEnv;
        const bool haveEnv =
            raw_read_all(nolaSav, nolaBin) &&
            s2m_vault::meta::decode_envelope(
                std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(nolaBin.data()), nolaBin.size()), decEnv);
        check(haveEnv && decEnv.players.count(ckey) && decEnv.players[ckey].legacy_v1_payload == gear10,
              "v1-loadout: the S| loadout is persisted inside nola_<hguid>.sav");

        // 4. A loadout stamped for a later kh is not replayed into a rolled-back save.
        s2m_vault::host_on_load(h5);
        s2m_vault::host_set_timeline("campA", 20, false);
        peerSync(h5, ckey);
        pushPlayer("campA", ckey, 3, "V1|900|100;I|1|ExoSuit");
        s2m_vault::host_set_timeline("campA", 5, false);
        check(!s2m_vault::host_load_payload(h5, ckey, out, src) && src == "pre_client_clone",
              "v1-loadout: a loadout stamped ahead of the rolled-back kh is gated");

        // 5. A payload naming another campaign never merges into the current one.
        peerSync(h5, ckey);
        clearLogs();
        send_vb("S|4|latest|" + ckey + "|0/1|V1|1|100;T|campB|30");
        check(sawLog("vault.save act=skip why=diff_cid"), "v1-loadout: a cross-campaign S| upload is skipped");

        // 6. A fenced peer's S| upload (still on the pre-load save) is dropped, not merged.
        s2m_vault::host_on_load(h10);
        s2m_vault::host_set_timeline("campA", 10, false);
        clearLogs();
        send_vb("S|5|latest|" + ckey + "|0/1|V1|2|100;I|1|Stale");
        check(sawLog("vault.save act=skip why=fenced"), "v1-loadout: an S| upload while the peer is fenced is skipped");

        // 7. hostLoadBusy & s2m_load_begins deltas pause the periodic Q|...|latest ask.
        G.nowS = 105.0;
        G.vaultTick();
        check(G.vaProducer(0).rfind("Q|", 0) == 0, "v1-loadout: baseline vaultTick emits the periodic Q|...|latest");
        G.nowS = 125.0;
        G.vaultTick(); // let the previous ask expire; periodicAt = 135.0
        s2m_vault::host_set_timeline("campA", -1, true);
        G.nowS = 140.0;
        G.vaultTick();
        check(G.vaProducer(0).empty(), "v1-loadout: hostLoadBusy pauses the periodic Q|...|latest");
        s2m_vault::host_set_timeline("campA", 10, false);
        G.loadBeginsN = 5;
        G.nowS = 141.0;
        G.vaultTick();
        check(G.vaProducer(0).empty(), "v1-loadout: an s2m_load_begins delta pauses the periodic Q|...|latest");
        s2m_vault::host_on_load(h10);
        G.nowS = 142.0;
        G.vaultTick();
        check(G.vaProducer(0).rfind("Q|", 0) == 0,
              "v1-loadout: the periodic Q|...|latest resumes once host_on_load settles");
    }

    // -------------------------------------------------------------------------
    // A save-watcher tick naming a .sav written before the current load must not take the timeline over
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        const std::string hOld = "2843d8222843d8222843d8222843d822";
        const std::string hStale = "689b11ed689b11ed689b11ed689b11ed";
        const std::string hNew = "0badc0de0badc0de0badc0de0badc0de";
        G.saveApiDir = (root / "saved").string();
        fs::create_directories(root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta", ec);

        auto sawLog = [&](const std::string &needle) {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find(needle) != std::string::npos)
                    return true;
            return false;
        };
        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };

        G.nowS = 1000.0;
        s2m_vault::host_on_load(hOld);
        s2m_vault::host_set_timeline("campA", 406, false);
        // host_out_va keeps repeating an unanswered Q|; clear it so each check sees only a new ask.
        auto drainAsk = [&] {
            const std::string q = G.vaProducer(0);
            if (q.rfind("Q|", 0) != 0)
                return;
            const size_t b1 = q.find('|');
            const size_t b2 = q.find('|', b1 + 1);
            if (b1 != std::string::npos && b2 != std::string::npos)
                send_vb("N|" + q.substr(b1 + 1, b2 - b1 - 1));
        };
        drainAsk();

        // The pre-load autosave was written before the load: it must be rejected, leaving H.curGuid alone.
        clearLogs();
        s2m_vault::host_on_save(hStale, unix_now_s() - 5.0);
        check(sawLog("vault.host_save_skip reason=stale_mtime") && G.vaProducer(0).empty(),
              "host-save-guard: a save written before the load is skipped (no re-ask on a stale guid)");

        // A save written after the load is the real new save and re-points the timeline.
        s2m_vault::host_on_save(hNew, unix_now_s() + 1.0);
        const std::string asked = G.vaProducer(0);
        check(asked.rfind("Q|", 0) == 0 && asked.find(hNew) != std::string::npos,
              "host-save-guard: a save written after the load is accepted and asked for");

        // Unknown write time: only the guid that was live before the load is rejected.
        s2m_vault::host_on_load(hOld); // preLoadGuid := hNew
        drainAsk();
        clearLogs();
        s2m_vault::host_on_save(hNew, 0.0);
        check(sawLog("vault.host_save_skip reason=preload_guid") && G.vaProducer(0).empty(),
              "host-save-guard: without a write time a superseded pre-load guid is still rejected");
    }

    // -------------------------------------------------------------------------
    // The legacy restore ACK (K|) is never starved by the post-restore confirm (P|)
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        const std::string g = "1234567890abcdef1234567890abcdef";
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = false;
        s2m_vault::client_on_host_save_loaded(g, 0, 1);
        G.mockPawnReady = true;
        s2x_is::Inst med;
        med.st.sid = "Medkit";
        med.n = 2;
        G.mockPawnItems = {med};
        G.nowS += 1.0;
        G.vaultTick();
        G.nowS += 1.0;
        G.vaultTick();
        const std::string gReq = G.vbProducer();
        check(gReq.rfind("G|", 0) == 0, "vb-order: the restore request is a #VB G|");
        size_t b1 = gReq.find('|');
        size_t b2 = (b1 != std::string::npos) ? gReq.find('|', b1 + 1) : std::string::npos;
        const std::string seq =
            (b1 != std::string::npos && b2 != std::string::npos) ? gReq.substr(b1 + 1, b2 - b1 - 1) : std::string("1");
        x0::Snap sn;
        G.vaConsumer("E|" + seq + "|" + g, sn); // seeds the restore ACK and arms the P| confirm
        const std::string afterE = G.vbProducer();
        check(afterE.rfind("K|", 0) == 0, "vb-order: the restore ACK K| wins over the post-restore P| confirm");
        G.nowS += 1.6; // past the 1.5 s ACK window, still inside the 2.0 s P| window
        check(G.vbProducer().rfind("P|", 0) == 0, "vb-order: the P| sync confirm still fires once K| expires");
    }

    // Track 10E: Vault #VB:N|<seq> clears hv.askOn immediately (unblocking SE/SR/TA) + client periodic dedupe + zero
    // "vault" urgencies
    reset_env(root);
    {
        G.flagsI["sharedstash"] = 1;
        G.isHost = true;
        G.isClient = false;
        G.roleCb("client", "host");
        G.urgents.clear();
        s2m_vault::host_on_load("11111111111111111111111111111111");
        // Advance past periodic gap so host_tick sets hv.askOn = true and emits Q|<seq>|latest on #VA.
        G.nowS += 35.0;
        G.vaultTick();
        std::string vaQ = G.vaProducer(0);
        check(vaQ.rfind("Q|", 0) == 0, "10E-#3a: Host periodic tick emits VA Q|<seq>|latest");
        uint64_t qSeq = 0;
        {
            auto bar1 = vaQ.find('|');
            auto bar2 = vaQ.find('|', bar1 + 1);
            qSeq = std::strtoull(vaQ.substr(bar1 + 1, bar2 - bar1 - 1).c_str(), nullptr, 10);
        }
        // Client sends SP (stash pull) while hv.askOn is true: the stash frame SE goes ahead of the pending Q|.
        send_vb("SP|77|0");
        check(G.vaProducer(0) == "SE|77|0", "10E-#3b: a pending stash SE goes ahead of the hv.askOn Q|");
        // Host receives #VB:N|<seq> -> clears hv.askOn, so once SE expires no Q| is left pending.
        send_vb("N|" + std::to_string(qSeq));
        G.nowS += 1.6;
        check(G.vaProducer(0).rfind("Q|", 0) != 0, "10E-#3c: #VB:N|<seq> clears hv.askOn so no Q| stays pending");

        // Client side: periodic dedupe skips upload & sends N|<seq>, resets on restore/session change.
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.urgents.clear();
        G.mockPawnReady = true;
        s2x_is::Inst med;
        med.st.sid = "Medkit";
        med.n = 2;
        G.mockPawnItems = {med};
        x0::Snap sn;
        G.vaConsumer("Q|101|latest", sn);
        std::string vb1 = G.vbProducer();
        check(vb1.rfind("S|101|latest|", 0) == 0, "10E-#3d: first periodic Q|101 uploads S|101");
        G.vaConsumer("A|101|0", sn);

        // Second periodic Q|102 with identical inventory -> emits N|102 instead of S|102!
        G.vaConsumer("Q|102|latest", sn);
        check(G.vbProducer() == "N|102", "10E-#3e: unchanged periodic Q|102 emits #VB:N|102 no-op reply");

        // Session change resets ACK cache -> Q|103 uploads S|103 again.
        G.peers[0].sessions += 1;
        G.vaConsumer("Q|103|latest", sn);
        check(G.vbProducer().rfind("S|103|latest|", 0) == 0,
              "10E-#3f: session change resets ACK cache so Q|103 uploads S|103");
        G.vaConsumer("A|103|0", sn);

        // Restore clears ACK cache -> Q|104 uploads S|104 again.
        s2m_vault::client_on_host_save_loaded("22222222222222222222222222222222", 1, 1);
        G.vaConsumer("E|100|22222222222222222222222222222222", sn);
        G.vaConsumer("Q|104|latest", sn);
        // Drain first_join_seed upload from E| first if active, or verify no N|104 is emitted.
        check(G.vbProducer().rfind("N|104", 0) != 0, "10E-#3g: restore resets ACK cache");

        bool anyVaultUrgent = false;
        for (const auto &u : G.urgents)
            if (u == "vault")
                anyVaultUrgent = true;
        check(!anyVaultUrgent, "10E-#3h: zero io_urgent(\"vault\") calls emitted");

        // 10E-#3i: #VB:N|<seq> never starves SP/TK/TS when sharedstash=1.
        G.roleCb("client", "client");
        G.peers[0].sessions += 1;
        G.vaConsumer("Q|105|latest", sn);
        G.vaConsumer("A|105|0", sn);
        G.vaConsumer("Q|106|latest", sn);
        check(G.vbProducer() == "N|106", "10E-#3i-pre: periodic Q|106 arms N|106");
        G.flagsI["sharedstash"] = 1;
        G.vaultTick();
        std::string sp = G.vbProducer();
        check(sp.rfind("SP|", 0) == 0, "10E-#3i: sharedstash SP takes priority over pending N|106");

        // 10E-#3j: non-Q #VA clears pending C.noopSeq / C.noopUntil.
        size_t bar1 = sp.find('|');
        size_t bar2 = sp.find('|', bar1 + 1);
        std::string pullSeqStr =
            (bar1 != std::string::npos && bar2 != std::string::npos) ? sp.substr(bar1 + 1, bar2 - bar1 - 1) : "1";
        G.vaConsumer("SE|" + pullSeqStr + "|0", sn);
        check(G.vbProducer().empty(), "10E-#3j: non-Q #VA (SE) clears pending N|106 as well as SP");

        G.mockPawnReady = false;
        G.mockPawnItems.clear();
        G.flagsI["sharedstash"] = 0;
    }

    // An empty serve after an acked upload: the client keeps its own record instead of adopting the host's gear.
    reset_env(root);
    {
        const std::string g1 = "3A3A3A3A3A3A3A3A3A3A3A3A3A3A3A3A";
        const std::string g2 = "3B3B3B3B3B3B3B3B3B3B3B3B3B3B3B3B";
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = true;
        s2x_is::Inst med;
        med.st.sid = "Medkit";
        med.n = 2;
        G.mockPawnItems = {med};
        x0::Snap sn;
        G.vaConsumer("Q|201|latest", sn);
        check(G.vbProducer().rfind("S|201|latest|", 0) == 0, "keep-own: setup uploads the client's own record");
        G.vaConsumer("A|201|0", sn);

        auto requestSeq = [&](const std::string &g) {
            G.mockPawnReady = false;
            s2m_vault::client_on_host_save_loaded(g, 1, 1);
            G.mockPawnReady = true;
            G.nowS += 1.0;
            G.vaultTick();
            G.nowS += 1.0;
            G.vaultTick();
            const std::string req = G.vbProducer();
            const size_t b1 = req.find('|');
            const size_t b2 = b1 != std::string::npos ? req.find('|', b1 + 1) : std::string::npos;
            return (req.rfind("G|", 0) == 0 && b2 != std::string::npos) ? req.substr(b1 + 1, b2 - b1 - 1)
                                                                        : std::string();
        };
        auto created = [&](const char *sid) {
            for (const auto &it : G.createdItems)
                if (std::get<0>(it) == sid)
                    return true;
            return false;
        };

        // The load left the host's gear on the pawn; the host answers "empty".
        s2x_is::Inst hostGear;
        hostGear.st.sid = "HostRifle";
        hostGear.n = 1;
        G.mockPawnItems = {hostGear};
        const std::string seq1 = requestSeq(g1);
        check(!seq1.empty(), "keep-own: the restore request is a #VB G|");
        vault_clear_logs();
        G.createdItems.clear();
        G.vaConsumer("E|" + seq1 + "|" + g1, sn);
        check(vault_log_has("vault.restore act=keep_own why=empty_serve_after_ack") &&
                  !vault_log_has("act=first_join_seed") && created("Medkit") && !created("HostRifle"),
              "keep-own: an empty serve after an acked upload re-applies the client's own record");
        check(vault_log_has("vault.upload act=start trigger=keep_own") && G.vbProducer().rfind("K|", 0) == 0,
              "keep-own: the host is acked and handed the client's own record, not the host copy");

        // A host that withholds on purpose (the save predates this character) still seeds from the host copy.
        const std::string seq2 = requestSeq(g2);
        vault_clear_logs();
        G.createdItems.clear();
        G.vaConsumer("E|" + seq2 + "|" + g2 + "|c", sn);
        check(vault_log_has("vault.restore act=first_join_seed") && !vault_log_has("act=keep_own"),
              "keep-own: a deliberate empty answer (|c) keeps the first-join seed");

        // A different host never inherits the previous host's record.
        G.peers[0].id = "otherHost";
        const std::string seq3 = requestSeq(g1);
        vault_clear_logs();
        G.vaConsumer("E|" + seq3 + "|" + g1, sn);
        check(vault_log_has("vault.restore act=first_join_seed") && !vault_log_has("act=keep_own"),
              "keep-own: an acked record from another host is never re-applied");
        G.peers[0].id.clear();
        G.mockPawnReady = false;
        G.mockPawnItems.clear();
    }

    // Track 11E: Quickslot stack_count=15 + missing-SID skip + 0x2f1fcd2 host_on_enqueue_save & #VS Host.shadow
    reset_env(root);
    {
        G.saveApiDir = (root / "saved").string();
        fs::create_directories(root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data");
        fs::create_directories(root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta");
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = true;
        G.mockEqIds.assign(17, 0);
        G.mockEqIds[12] = 701;
        s2x_is::Inst qMed{};
        qMed.uid = 701;
        qMed.n = 15;
        qMed.st.sid = "Medkit";
        s2x_is::Inst bagPack{};
        bagPack.uid = 702;
        bagPack.n = 3;
        bagPack.st.sid = "Bandage";
        G.mockPawnItems = {qMed, bagPack};
        G.createdItems.clear();
        G.failCreateSids.clear();

        // Trigger #VB upload to inspect captured payload ("W|12|Medkit|15")
        x0::Snap sn;
        G.vaConsumer("Q|201|latest", sn);
        std::string capVb = G.vbProducer();
        check(capVb.find(";W|12|Medkit|15") != std::string::npos,
              "11E-qs: quickslot Medkit stack_count=15 captured in W|12|Medkit|15");

        // Trigger #VS inv + modsub capture on client tick and verify Client emits I| and M| on #VS
        G.flagsI["vaultmodsub"] = 1;
        G.mockModSubCapture = {{"/Game/Mods/TestMod.TestMod_C", "bin", "AAECAwQF"}};
        G.nowS += 31.0; // past the 30 s modsub capture cache so the mock above is seen
        G.vaultTick();
        std::string vsPkt = G.vsProducer ? G.vsProducer() : std::string();
        check(vsPkt.rfind("I|", 0) == 0, "11E-vs: Client emits #VS I| compressed inv+vitals packet");
        {
            size_t p1 = vsPkt.find('|');
            size_t p2 = (p1 != std::string::npos) ? vsPkt.find('|', p1 + 1) : std::string::npos;
            if (p1 != std::string::npos && p2 != std::string::npos)
                G.vaConsumer("VSA|I|" + vsPkt.substr(p1 + 1, p2 - p1 - 1) + "|0", sn);
        }
        std::string vsModPkt = G.vsProducer ? G.vsProducer() : std::string();
        check(vsModPkt.rfind("M|", 0) == 0, "11E-vs-mod: Client emits #VS M| modsub packet matching host_in_vs fields");

        // A forced capture (leave) replaces an unacked #VS M| stream that carries the older blob.
        {
            auto mSeq = [](const std::string &pkt) { return std::strtoull(pkt.c_str() + 2, nullptr, 10); };
            auto mBody = [](const std::string &pkt) {
                std::vector<std::string> f;
                size_t at = 0;
                for (int i = 0; i < 5; ++i)
                {
                    const size_t e = pkt.find('|', at);
                    if (e == std::string::npos)
                        return std::string();
                    f.push_back(pkt.substr(at, e - at));
                    at = e + 1;
                }
                std::vector<uint8_t> raw;
                (void)x0::modsub::b64url_decode(pkt.substr(at), raw);
                return std::string(raw.begin(), raw.end());
            };
            const uint64_t oldSeq = mSeq(vsModPkt);
            G.mockModSubCapture = {{"/Game/Mods/TestMod.TestMod_C", "bin", "BBBBBBBB"}};
            G.nowS += 1.0;
            s2m_vault::client_push_now("leave");
            std::string leaveMod;
            for (int i = 0; i < 4 && leaveMod.empty(); ++i)
            {
                std::string pkt = G.vsProducer ? G.vsProducer() : std::string();
                if (pkt.rfind("I|", 0) == 0)
                {
                    const size_t p1 = pkt.find('|');
                    const size_t p2 = pkt.find('|', p1 + 1);
                    G.vaConsumer("VSA|I|" + pkt.substr(p1 + 1, p2 - p1 - 1) + "|0", sn);
                }
                else if (pkt.rfind("M|", 0) == 0)
                    leaveMod = pkt;
            }
            check(!leaveMod.empty() && mSeq(leaveMod) > oldSeq && mBody(leaveMod).find("BBBBBBBB") != std::string::npos,
                  "11E-vs-mod-leave: a forced capture restarts the in-flight #VS M| stream with the fresher blob");
        }

        // After a restore the Client ticks the subsystem verify and warns exactly once.
        {
            G.uiMsgs.clear();
            G.modVerifyTicks = 0;
            G.modVerifyActive = true;
            G.modVerifyNext = s2x_modsub::RestoreVerify::Act::none;
            G.mockPawnReady = true;
            G.nowS += 0.5;
            G.vaultTick();
            check(G.modVerifyTicks >= 1 && G.modVerifyReady && G.uiMsgs.empty(),
                  "11E-verify: an active restore verify is ticked with the pawn ready, no message");
            G.modVerifyNext = s2x_modsub::RestoreVerify::Act::warn;
            G.nowS += 0.5;
            G.vaultTick();
            G.nowS += 0.5;
            G.vaultTick();
            size_t warns = 0;
            for (const auto &m : G.uiMsgs)
                warns += m == "vault_mod" ? 1 : 0;
            check(warns == 1, "11E-verify: a final mismatch tells the player once");
        }
        G.flagsI["vaultmodsub"] = 0;
        G.mockModSubCapture.clear();

        // Verify restore restores W|12|Medkit|15 as n=15 and skips MissingModGun without aborting Bandage
        G.failCreateSids.insert("MissingModGun");
        G.createdItems.clear();
        G.mockPawnReady = false;
        s2m_vault::client_on_host_save_loaded("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 0, 1);
        G.mockPawnReady = true;
        G.nowS += 1.0;
        G.vaultTick();
        G.nowS += 1.0;
        G.vaultTick();
        std::string gReq = G.vbProducer();
        check(gReq.rfind("G|", 0) == 0, "11E-restore: client requests legacy VA R restore");
        size_t g1 = gReq.find('|');
        size_t g2 = (g1 != std::string::npos) ? gReq.find('|', g1 + 1) : std::string::npos;
        std::string rSeqStr =
            (g1 != std::string::npos && g2 != std::string::npos) ? gReq.substr(g1 + 1, g2 - g1 - 1) : "101";
        G.vaConsumer("R|" + rSeqStr + "|latest|exact|0/1|V1|500|100;W|12|Medkit|15;I|1|MissingModGun;I|4|Bandage", sn);
        bool gotMed15 = false, gotBand4 = false;
        for (const auto &it : G.createdItems)
        {
            if (std::get<0>(it) == "Medkit" && std::get<1>(it) == 15)
                gotMed15 = true;
            if (std::get<0>(it) == "Bandage" && std::get<1>(it) == 4)
                gotBand4 = true;
        }
        check(gotMed15 && gotBand4 && !s2m_vault::client_hydration_busy(),
              "11E-restore: restores quickslot stack_count=15, skips missing SID, preserves valid pack items");
        // After the legacy G|->R| restore the Client must push inventory so Host.shadow is filled
        G.nowS += 0.2;
        G.vaultTick();
        std::string vsAfterR = G.vsProducer ? G.vsProducer() : std::string();
        check(vsAfterR.rfind("I|", 0) == 0,
              "11.1-restore: legacy R| restore forces a #VS I| push (Host.shadow populated)");

        // Switch to Host (mockPawnReady=false so Host capture doesn't collide with same-process client ckey):
        // deliver #VS I| and #VS M| into Host.shadow, call host_on_enqueue_save, verify nola_<hguid>.sav written
        G.mockPawnReady = false;
        G.mockEqIds.clear();
        G.mockPawnItems.clear();
        G.failCreateSids.clear();
        G.isHost = true;
        G.isClient = false;
        G.flagsI["sharedstash"] = 1;
        G.roleCb("client", "host");
        // A #VS merge is only trusted once the Host timeline has settled (curKh >= 0) — model the save load.
        s2m_vault::host_set_timeline("campE", 1, false);
        if (G.vsConsumer && !vsPkt.empty())
            G.vsConsumer(vsPkt, sn, 0);
        if (G.vsConsumer && !vsModPkt.empty())
            G.vsConsumer(vsModPkt, sn, 0);
        const std::string hGuid = "1234567890ABCDEF1234567890ABCDEF";
        const fs::path dataSav = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data" / (hGuid + ".sav");
        raw_write_atomic(dataSav, "SAVEDATA");
        std::vector<uint8_t> dummyRaw(4096, 0x42);
        s2m_vault::host_on_enqueue_save(hGuid, dummyRaw.data(), dummyRaw.size());

        // E2E: host_build_sx_pkg -> client_take_raw_world. ap must carry every quest_log event (cli_n == kh)
        // even when the live kh is stale, and the Host must refuse while a load is settling.
        {
            G.oodleReady = true;
            std::string qlog;
            for (int i = 0; i < 12; ++i)
                qlog += std::to_string(i + 1) + ".5\tev_" + std::to_string(i % 3) + "\r\n";
            raw_write_atomic(root / "bridge" / "quest_log.txt", qlog);
            const std::string cdcGuid = "FEDCBA0987654321FEDCBA0987654321";
            std::vector<uint8_t> raw2(96 * 1024);
            uint32_t rs = 12345u;
            for (auto &b : raw2)
            {
                rs = rs * 1664525u + 1013904223u;
                b = static_cast<uint8_t>(rs >> 24);
            }
            s2m_vault::host_set_timeline("campx", 10, false); // stale: log already holds 12 events
            s2m_vault::host_on_enqueue_save(cdcGuid, raw2.data(), raw2.size());
            std::string pkg;
            bool builtPkg = false;
            for (int ms = 0; ms < 500; ms += 5)
            {
                if (G.sxBuilder && G.sxBuilder("w", "", pkg))
                {
                    builtPkg = true;
                    break;
                }
                if (pkg != "WAIT")
                    break;
                Sleep(5);
            }
            check(builtPkg && pkg.rfind("NOLA_CDC1", 0) == 0,
                  "11.1-e2e: Host builds NOLA_CDC1 once kh and quest_log are settled");
            std::string pkgBusy;
            s2m_vault::host_set_timeline("campx", 12, true);
            check(G.sxBuilder && !G.sxBuilder("w", "", pkgBusy) && pkgBusy == "WAIT",
                  "11.1-e2e: Host refuses NOLA_CDC1 with WAIT while a load is busy");
            s2m_vault::host_set_timeline("campx", 12, false);

            std::string hg, cid, ap, rw, err;
            int hs = 0, kh = 0;
            bool hasPos = false;
            double hpos[3] = {};
            const bool took = s2m_vault::client_take_raw_world(pkg, hg, cid, hs, kh, ap, hasPos, hpos, rw, err);
            check(took && hg == cdcGuid && rw.size() == raw2.size(), "11.1-e2e: Client decodes the CDC world");
            int evSum = 0;
            size_t lp = 0;
            while (lp < ap.size())
            {
                size_t le = ap.find('\n', lp);
                std::string ln = ap.substr(lp, le == std::string::npos ? std::string::npos : le - lp);
                lp = le == std::string::npos ? ap.size() : le + 1;
                size_t q = 0;
                while (q < ln.size() && ln[q] >= '0' && ln[q] <= '9')
                    ++q;
                if (q > 0 && q + 1 < ln.size() && ln[q] == '\t')
                    evSum += std::atoi(ln.substr(0, q).c_str());
            }
            check(kh == 12 && evSum == 12 && ap.rfind("#S2CA 1", 0) == 0,
                  "11.1-e2e: ap applied events == saved kh (12), not 0 and not the stale live kh");
            bool same = false, hasCli = false;
            double cp[3] = {};
            check(s2m_vault::client_prefetched_spawn_input(cdcGuid, same, hasCli, cp),
                  "11.1-e2e: envelope prefetched for spawn/restore decisions");
            G.oodleReady = false;
        }
    }

    // modsub capture is cached (30 s) not per host_tick; binary blob keeps a 155 KB entry; cap log once
    {
        G.mockPawnReady = true;
        G.mockEqIds.assign(17, 0);
        G.mockPawnItems.clear();
        G.flagsI["vaultmodsub"] = 1;
        G.mockModSubCapture = {{"/Game/ModConfigurationMenu/MWS_MCM.MWS_MCM_C", "bin", std::string(155826, 'A')}};
        G.nowS += 100.0;
        G.modCaptureCalls = 0;
        for (int i = 0; i < 10; ++i)
        {
            G.nowS += 2.0;
            G.vaultTick();
        }
        check(G.modCaptureCalls == 1, "11.1-modsub: 10 host ticks over 20 s capture modsub once, not every 2 s");
        auto capLogs = [] {
            int n = 0;
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find("vault.modsub_cap") != std::string::npos)
                    ++n;
            return n;
        };
        check(capLogs() == 0, "11.1-modsub: 155 KB MCM entry fits the binary envelope cap (no vault.modsub_cap)");
        G.mockModSubCapture = {{"/Game/ModConfigurationMenu/MWS_MCM.MWS_MCM_C", "bin", std::string(1400000, 'A')}};
        G.modCaptureCalls = 0;
        for (int i = 0; i < 100; ++i)
        {
            G.nowS += 2.0;
            G.vaultTick();
        }
        check(G.modCaptureCalls >= 2 && G.modCaptureCalls <= 8,
              "11.1-modsub: 200 s of ticks re-capture only ~every 30 s");
        check(capLogs() == 1,
              "11.1-modsub: oversized entry logs vault.modsub_cap once per class+size, not every capture");
        G.modCaptureCalls = 0;
        G.roleCb("host", "host");
        G.nowS += 2.0;
        G.vaultTick();
        check(G.modCaptureCalls == 1, "11.1-modsub: role/load boundary drops the cached capture (no stale blobs)");
        G.flagsI["vaultmodsub"] = 0;
        G.mockModSubCapture.clear();
        G.mockPawnReady = false;
    }

    // World-ledger rollback hole + world_mod_kv/player_mod_kv + tombstone non-resurrection
    {
        const std::string gA = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
        const std::string gB = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
        const std::string gC = "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC";
        const fs::path nolaDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        const fs::path dataDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data";

        // Save A: campA with A-ledgers + world_mod_kv + host player_mod_kv
        G.saveApiDir = (root / "saved").string();
        raw_write_atomic(dataDir / (gA + ".sav"), "SAV_A");
        raw_write_atomic(dataDir / (gB + ".sav"), "SAV_B");
        raw_write_atomic(dataDir / (gC + ".sav"), "SAV_C");
        s2m_vault::host_set_timeline("campA", 2, false);
        raw_write_atomic(root / "bridge" / "quest_log.id", "campA\n");
        raw_write_atomic(root / "bridge" / "quest_log.txt", "1.0\tev_a1\r\n2.0\tev_a2\r\n");
        raw_write_atomic(root / "bridge" / "rw_ledger.txt", "1\t2\tqA\t10\tmed\r\n");
        raw_write_atomic(root / "bridge" / "taken.txt", "loot_A\r\n");
        raw_write_atomic(root / "bridge" / "art_taken.txt", "art_A\r\n");
        raw_write_atomic(root / "bridge" / "stash_ledger.txt", "1.0\t+gunA\r\n");
        raw_write_atomic(root / "bridge" / "s2_blk_ledger.txt", "N\tnpcA\t100\r\n");
        G.worldKv = std::string("NKV\x01", 4) + "W_A";
        G.dobjLive = {"brk_A"};
        G.mockPawnReady = true;
        G.playerKv[1] = std::string("NKV\x01", 4) + "P_HOST_A";

        // Send #VS I| for client "ck_cli" with populated player_mod_kv, then delete last key -> 4B sentinel
        auto sendCliVs = [&](uint64_t seq, const std::string &kv) {
            s2m_vault::meta::EnvPlayer cep;
            cep.ckey = "ck_cli";
            cep.player_mod_kv = kv;
            auto cbin = s2m_vault::meta::encode_player_blob(cep);
            std::string cb64 = x0::modsub::b64url_encode(cbin.data(), cbin.size());
            G.vsConsumer("I|" + std::to_string(seq) + "|campA|ck_cli|0/1|" + cb64, x0::Snap{}, 0);
        };
        sendCliVs(501, std::string("NKV\x01", 4) + "CLI_K1");
        sendCliVs(502, std::string("NKV\x01", 4)); // tombstone empty map (4B sentinel)
        s2m_vault::host_on_enqueue_save(gA, nullptr, 0);

        for (int ms = 0; ms < 500 && !fs::exists(nolaDir / ("nola_" + gA + ".sav")); ms += 5)
            Sleep(5);
        std::string binA;
        s2m_vault::meta::EnvEnvelope envA;
        check(raw_read_all(nolaDir / ("nola_" + gA + ".sav"), binA) &&
                  s2m_vault::meta::decode_envelope(
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(binA.data()), binA.size()), envA) &&
                  envA.players.count("ck_cli") && envA.players["ck_cli"].player_mod_kv == std::string("NKV\x01", 4),
              "12-kv-tombstone: deleting last player_mod_kv key keeps 4B sentinel without resurrecting old KV");

        // Live-receive #XM player KV for client view 0 ("ck_cli") and verify it updates H.shadow
        if (G.hostRxPlayerKvCb)
            G.hostRxPlayerKvCb(0, 2, std::string("NKV\x01", 4) + "CLI_LIVE");
        s2m_vault::host_on_enqueue_save(gB, nullptr, 0);
        for (int ms = 0; ms < 500 && !fs::exists(nolaDir / ("nola_" + gB + ".sav")); ms += 5)
            Sleep(5);
        std::string binB;
        s2m_vault::meta::EnvEnvelope envB;
        check(raw_read_all(nolaDir / ("nola_" + gB + ".sav"), binB) &&
                  s2m_vault::meta::decode_envelope(
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(binB.data()), binB.size()), envB) &&
                  envB.players.count("ck_cli") &&
                  envB.players["ck_cli"].player_mod_kv == std::string("NKV\x01", 4) + "CLI_LIVE",
              "12-kv-live: #XM player RX live-updates Host.shadow player_mod_kv");

        // Advance disk ledgers & KV to Save B (future state that must be rolled back on F9 -> A)
        s2m_vault::host_set_timeline("campB", 5, false);
        raw_write_atomic(root / "bridge" / "quest_log.id", "campB\n");
        raw_write_atomic(root / "bridge" / "quest_log.txt", "1.0\tev_b1\r\n2.0\tev_b2\r\n3.0\tev_b3\r\n");
        raw_write_atomic(root / "bridge" / "rw_ledger.txt", "9\t3\tqB\t99\tammo\r\n");
        raw_write_atomic(root / "bridge" / "taken.txt", "loot_B\r\n");
        raw_write_atomic(root / "bridge" / "art_taken.txt", "art_B\r\n");
        raw_write_atomic(root / "bridge" / "stash_ledger.txt", "9.0\t+gunB\r\n");
        raw_write_atomic(root / "bridge" / "s2_blk_ledger.txt", "N\tnpcB\t200\r\n");
        G.worldKv = std::string("NKV\x01", 4) + "W_B";
        G.dobjLive = {"brk_A", "brk_B"};
        G.playerKv[1] = std::string("NKV\x01", 4) + "P_HOST_B";

        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };
        auto sawLog = [&](const std::string &needle) {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find(needle) != std::string::npos)
                    return true;
            return false;
        };

        // The game begins loading save A: the lists a tick acts on are A's at once, before host_on_load runs, except
        // the broken-object list, which waits for the new level. Only evidence that the load was abandoned hands the
        // later lists back; time does not.
        {
            auto rdBr = [&](const char *f) {
                std::string t;
                x0::read_text((root / "bridge" / f).wstring(), t);
                return t;
            };
            G.flagsI["loadswap"] = 1;
            G.loadGuid = gA;
            G.worldGen = 5;
            G.vaultTick(); // seeds the load counter
            const int iBase = G.itemsReloadCalls;
            const int dBase = G.dobjRestoreCalls;
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            clearLogs();
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n" && rdBr("art_taken.txt") == "art_A\n",
                  "12-load-swap: a load start puts the stored looted and artifact lists of that save in place");
            check(G.itemsReloadCalls == iBase + 1 && G.worldKv == std::string("NKV\x01", 4) + "W_A",
                  "12-load-swap: a load start puts the mod key-value list in place and reloads items");
            check(G.dobjRestoreCalls == dBase && sawLog("vault.load_swap act=swap"),
                  "12-load-swap: the broken-object list is not applied while the old world still runs");

            // A slow load: far past any fixed limit, still in the old world and then in flight.
            G.nowS += 400.0;
            clearLogs();
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n" && rdBr("art_taken.txt") == "art_A\n" &&
                      G.worldKv == std::string("NKV\x01", 4) + "W_A" && G.dobjRestoreCalls == dBase &&
                      !sawLog("vault.load_swap act=undo"),
                  "12-load-swap: a slow load keeps the new lists, nothing is handed back on elapsed time");
            s2m_vault::host_set_timeline("campB", 5, true);
            G.nowS += 400.0;
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n" && !sawLog("vault.load_swap act=undo"),
                  "12-load-swap: a load the save module still reports in flight is not undone");

            // The level changes: only now does the broken-object list go in, and the swap is final.
            G.worldGen = 6;
            G.nowS += 1.0;
            G.vaultTick();
            check(G.dobjRestoreCalls == dBase + 1 && G.lastDobjRestored == std::vector<std::string>{"brk_A"} &&
                      sawLog("vault.load_swap act=level_changed"),
                  "12-load-swap: the broken-object list goes in once the level has changed");
            s2m_vault::host_set_timeline("campB", 5, false);
            G.nowS += 400.0;
            clearLogs();
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n" && G.dobjRestoreCalls == dBase + 1 &&
                      !sawLog("vault.load_swap act=undo"),
                  "12-load-swap: after the level change nothing is handed back");

            // A load that ends without settling while the old world runs: the lists of that world return and the
            // broken-object list was never touched.
            raw_write_atomic(root / "bridge" / "taken.txt", "loot_B\r\n");
            raw_write_atomic(root / "bridge" / "art_taken.txt", "art_B\r\n");
            G.worldKv = std::string("NKV\x01", 4) + "W_B";
            G.dobjLive = {"brk_A", "brk_B"};
            s2m_vault::host_set_timeline("campB", 5, false);
            const int dBase2 = G.dobjRestoreCalls;
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            clearLogs();
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n" && sawLog("vault.load_swap act=swap"),
                  "12-load-swap: a second load start swaps again");
            s2m_vault::host_set_timeline("campB", 5, true);
            clearLogs();
            s2m_vault::host_set_timeline("campB", 5, false);
            check(rdBr("taken.txt") == "loot_B\n" && rdBr("art_taken.txt") == "art_B\n" &&
                      G.worldKv == std::string("NKV\x01", 4) + "W_B" && G.dobjRestoreCalls == dBase2 &&
                      sawLog("vault.load_swap act=undo why=load_ended_unsettled"),
                  "12-load-swap: a load that ends without settling gives the old world's lists back");

            // A load that starts for a save with no envelope abandons the swap of the load before it.
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n", "12-load-swap: setup swaps for save A again");
            G.loadGuid = "DEADBEEFDEADBEEFDEADBEEFDEADBEEF";
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            clearLogs();
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_B\n" && sawLog("vault.load_swap act=undo why=superseded_no_envelope"),
                  "12-load-swap: a load of a save with no envelope hands the earlier swap back");

            // The end of the session is evidence too.
            G.loadGuid = gA;
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n", "12-load-swap: setup swaps for save A once more");
            clearLogs();
            s2m_vault::host_set_timeline("", -1, false);
            check(rdBr("taken.txt") == "loot_B\n" && sawLog("vault.load_swap act=undo why=session_end"),
                  "12-load-swap: the end of the session hands the lists back");

            // A save the game writes while the swap is armed and the old world still runs is the old world's: the
            // lists it reads are handed back first. Once the new world is up the swap stands.
            const std::string gSave = "7C7C7C7C7C7C7C7C7C7C7C7C7C7C7C7C";
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n", "12-load-swap: setup swaps for save A before a save");
            clearLogs();
            s2m_vault::host_on_enqueue_save(gSave, nullptr, 0);
            check(rdBr("taken.txt") == "loot_B\n" && sawLog("vault.load_swap act=undo why=save_while_pending"),
                  "12-load-swap: a save written while the old world still runs gets the old world's lists");
            G.loadBeginsN += 1;
            G.nowS += 1.0;
            G.vaultTick();
            G.worldGen += 1; // the new level is up, the tick has not seen it yet
            clearLogs();
            s2m_vault::host_on_enqueue_save(gSave, nullptr, 0);
            check(rdBr("taken.txt") == "loot_A\n" && !sawLog("vault.load_swap act=undo"),
                  "12-load-swap: a save written once the new world is up keeps the swapped lists");
            G.nowS += 1.0;
            G.vaultTick();

            G.loadBeginsN += 1;
            G.nowS += 1.0;
            G.vaultTick();
            check(rdBr("taken.txt") == "loot_A\n", "12-load-swap: a later load start swaps again");
        }

        // Rollback load to Save A!
        const int qBefore = G.questReloadCalls;
        const int iBefore = G.itemsReloadCalls;
        const int lBefore = G.lockReloadCalls;
        s2m_vault::host_on_load(gA);

        auto rdNorm = [&](const char *f) {
            std::string t;
            x0::read_text((root / "bridge" / f).wstring(), t);
            return t;
        };
        check(rdNorm("quest_log.id") == "campA\n" && rdNorm("quest_log.txt") == "1.0\tev_a1\n2.0\tev_a2\n" &&
                  rdNorm("rw_ledger.txt") == "1\t2\tqA\t10\tmed\n" && rdNorm("taken.txt") == "loot_A\n" &&
                  rdNorm("art_taken.txt") == "art_A\n" && rdNorm("stash_ledger.txt") == "1.0\t+gunA\n" &&
                  rdNorm("s2_blk_ledger.txt") == "N\tnpcA\t100\n",
              "12-rollback: host_on_load restores quest_log.id and all 6 bridge_dir ledgers from NolaMeta");
        check(G.questReloadCalls == qBefore + 1 && G.itemsReloadCalls == iBefore + 1 &&
                  G.lockReloadCalls == lBefore + 1,
              "12-rollback: host_on_load reloads quest, items & lock modules");
        check(G.worldKv == std::string("NKV\x01", 4) + "W_A" && G.playerKv[1] == std::string("NKV\x01", 4) + "P_HOST_A",
              "12-kv: host_on_load restores world_mod_kv and host player_mod_kv");
        G.nowS += 200.0;
        clearLogs();
        G.vaultTick();
        check(rdNorm("taken.txt") == "loot_A\n" && !sawLog("vault.load_swap act=undo"),
              "12-load-swap: host_on_load confirms the swap, nothing is handed back afterwards");
        G.dobjLive.clear();

        // Next F5 (save C) must persist A's ledgers + W_A (with 4096B raw so CDC indexes C for client test below)
        std::vector<uint8_t> rawC(4096, 0x33);
        s2m_vault::host_on_enqueue_save(gC, rawC.data(), rawC.size());
        for (int ms = 0; ms < 500 && !fs::exists(nolaDir / ("nola_" + gC + ".sav")); ms += 5)
            Sleep(5);
        std::string binC;
        s2m_vault::meta::EnvEnvelope envC;
        check(raw_read_all(nolaDir / ("nola_" + gC + ".sav"), binC) &&
                  s2m_vault::meta::decode_envelope(
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(binC.data()), binC.size()), envC) &&
                  envC.header.cid == "campA" && envC.world.loot_taken == "loot_A\n" &&
                  envC.world.world_mod_kv == std::string("NKV\x01", 4) + "W_A",
              "12-rollback-f5: next F5 after rollback persists rolled-back ledgers and world_mod_kv");

        // Build CDC pkg on host with empty cid + matching host ckey so client_prefetched_spawn_input tests Item 4
        G.oodleReady = true;
        s2m_vault::host_set_timeline("", 2, false);
        // Wait for CDC index of gC
        std::string pkgC;
        bool builtC = false;
        for (int ms = 0; ms < 500; ms += 5)
        {
            if (G.sxBuilder && G.sxBuilder("w", "", pkgC))
            {
                builtC = true;
                break;
            }
            if (pkgC != "WAIT")
                break;
            Sleep(5);
        }
        check(builtC && pkgC.rfind("NOLA_CDC1", 0) == 0, "12-cdc-c: Host builds NOLA_CDC1 for gC");

        // Switch to Client, wipe local KV, take raw world, verify world_mod_kv + player_mod_kv + Item 4 sameCampaignOut
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.worldKv.assign("NKV\x01", 4);
        G.playerKv.clear();
        std::string outHg, outCid, outAp, outRw, outErr;
        int outHs = 0, outKh = 0;
        bool outHasPos = false;
        double outPos[3] = {};
        check(s2m_vault::client_take_raw_world(pkgC, outHg, outCid, outHs, outKh, outAp, outHasPos, outPos, outRw,
                                               outErr) &&
                  G.worldKv == std::string("NKV\x01", 4) + "W_A" &&
                  G.playerKv[1] == std::string("NKV\x01", 4) + "P_HOST_A",
              "12-kv-cli: client_take_raw_world imports world_mod_kv and client player_mod_kv");
        bool sameCamp = false, hasCliPos = false;
        double cliPos[3] = {};
        check(s2m_vault::client_prefetched_spawn_input(gC, sameCamp, hasCliPos, cliPos) && sameCamp,
              "12-prefetch: client_prefetched_spawn_input sets sameCampaignOut when pit matches even if cid is empty");
        G.isHost = true;
        G.isClient = false;
        G.roleCb("client", "host");
        G.oodleReady = false;

        // Verify !metaLoaded clears world_mod_kv & player_mod_kv
        s2m_vault::host_on_load("99999999999999999999999999999999");
        check(G.worldKv == std::string("NKV\x01", 4) && G.playerKv.find(1) == G.playerKv.end(),
              "12-kv-clear: host_on_load without NolaMeta clears world_mod_kv and host player_mod_kv");

        // Stage 3 Fix 4: prologue rollback (empty cid) deletes stale quest_log.id
        {
            const std::string gPro = "DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD";
            raw_write_atomic(dataDir / (gPro + ".sav"), "SAV_PRO");
            raw_write_atomic(root / "bridge" / "quest_log.id", "campStale\n");
            s2m_vault::meta::EnvEnvelope proEnv;
            proEnv.header.hguid = gPro;
            proEnv.header.cid.clear();
            auto proBytes = s2m_vault::meta::encode_envelope(proEnv);
            raw_write_atomic(nolaDir / ("nola_" + gPro + ".sav"),
                             std::string_view(reinterpret_cast<const char *>(proBytes.data()), proBytes.size()));
            s2m_vault::host_on_load(gPro);
            check(!fs::exists(root / "bridge" / "quest_log.id"),
                  "12-prologue-cid: host_on_load with empty cid deletes stale quest_log.id");
        }

        // Stage 3 Fix 3: HotSessionHandoff capture/restore preserves live world_mod_kv & host player_mod_kv
        {
            G.worldKv = std::string("NKV\x01", 4) + "HOT_W";
            G.playerKv[1] = std::string("NKV\x01", 4) + "HOT_P";
            check(static_cast<bool>(G.hotCapturer), "12-hot-kv: hot capturer registered");
            if (G.hotCapturer)
                G.hotCapturer(G.hotHandoff);
            check(!G.hotBlob.empty(), "12-hot-kv: hot capture saves shadow blob even when only KV populated");
            G.worldKv.assign("NKV\x01", 4);
            G.playerKv.clear();
            G.modInit();
            check(G.worldKv == std::string("NKV\x01", 4) + "HOT_W" &&
                      G.playerKv[1] == std::string("NKV\x01", 4) + "HOT_P",
                  "12-hot-kv: hot_restore imports world_mod_kv and host player_mod_kv into s2x_modbus");
        }
        G.mockPawnReady = false;
    }

    // -------------------------------------------------------------------------
    // Rollback to an un-archived save must not replay a future client loadout (cdc_env / H.shadow)
    // -------------------------------------------------------------------------
    reset_env(root / "r14");
    {
        const fs::path r14 = root / "r14";
        G.saveApiDir = (r14 / "saved").string();
        const fs::path hostMeta = r14 / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        fs::create_directories(hostMeta, ec);
        fs::create_directories(r14 / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data", ec);

        const std::string ckey = "r14rollbackck";
        const std::string ckeyFwd = "r14forwardck";
        const std::string hFuture = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";   // kh=3302, .nola_meta present
        const std::string hPast = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";     // kh=1996, NO .nola_meta
        const std::string hPastMeta = "cccccccccccccccccccccccccccccccc"; // kh=1996, .nola_meta present
        const std::string hAhead = "dddddddddddddddddddddddddddddddd";    // kh=2500 save target

        auto writeMeta = [&](const std::string &hguid, int kh, const std::string &who, int64_t money, int firstKh,
                             int latestKh) {
            s2m_vault::meta::EnvEnvelope env;
            env.header.hguid = hguid;
            env.header.cid = "campR";
            env.header.kh = kh;
            s2m_vault::meta::EnvPlayer ep;
            ep.ckey = who;
            ep.money = money;
            ep.first_kh = firstKh;
            ep.latest_kh = latestKh;
            env.players[who] = ep;
            auto bytes = s2m_vault::meta::encode_envelope(env);
            raw_write_atomic(hostMeta / ("nola_" + hguid + ".sav"),
                             std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
        };
        // #VS I| upload straight into H.shadow (same wire form the Client emits).
        auto pushInv = [&](const std::string &cid, const std::string &who, uint64_t seq, int64_t money) {
            s2m_vault::meta::EnvPlayer ep;
            ep.ckey = who;
            ep.money = money;
            std::vector<uint8_t> bin = s2m_vault::meta::encode_player_blob(ep);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            x0::Snap sn;
            G.vsConsumer("I|" + std::to_string(seq) + "|" + cid + "|" + who + "|0/1|" + b64, sn, 0);
        };
        // #VB P|<seq>|<hguid>|<ckey>: the Client's post-restore confirm that lifts the Host's #VS fence.
        uint64_t syncSeq = 0;
        auto peerSync = [&](const std::string &hguid, const std::string &who) {
            send_vb("P|" + std::to_string(++syncSeq) + "|" + hguid + "|" + who);
        };
        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };
        auto sawLog = [&](const std::string &needle) {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find(needle) != std::string::npos)
                    return true;
            return false;
        };

        int64_t money = 0;
        int firstKh = -1, latestKh = -1;

        // (a-pre) Host sits on the future save kh=3302 with its .nola_meta: the client record is exact and visible.
        writeMeta(hFuture, 3302, ckey, 35211, 3302, 3302);
        s2m_vault::host_on_load(hFuture);
        s2m_vault::host_set_timeline("campR", 3302, false);
        check(s2m_vault::host_env_player_snapshot(hFuture, ckey, money, firstKh, latestKh) && money == 35211 &&
                  latestKh == 3302,
              "exact .nola_meta snapshot exposes the kh=3302 client record");

        // (a) Roll back to kh=1996 WITHOUT .nola_meta: the stale future record must not survive.
        clearLogs();
        s2m_vault::host_on_load(hPast);
        s2m_vault::host_set_timeline("campR", 1996, false);
        const bool futureDropped = !s2m_vault::host_env_player_snapshot(hPast, ckey, money, firstKh, latestKh);
        std::string out, src;
        const bool legacyOpen = s2m_vault::host_load_payload(hPast, ckey, out, src);
        check(futureDropped && sawLog("vault.timeline act=shadow_clear why=no_nola_meta"),
              "rollback to an un-archived .sav clears the stale H.shadow bucket");
        check(!legacyOpen, "rollback to an un-archived .sav serves no client vault payload (save-native loadout)");

        // (b) Same kh=1996 but WITH .nola_meta: the archived snapshot is restored cleanly.
        writeMeta(hPastMeta, 1996, ckeyFwd, 22120, 1996, 1996);
        s2m_vault::host_on_load(hPastMeta);
        s2m_vault::host_set_timeline("campR", 1996, false);
        check(s2m_vault::host_env_player_snapshot(hPastMeta, ckeyFwd, money, firstKh, latestKh) && money == 22120,
              "kh=1996 save WITH .nola_meta restores its exact client snapshot");

        // (c) Timeline rewind with no load at all: the envelope gate drops the future record on its own.
        s2m_vault::host_set_timeline("campR", 3302, false);
        peerSync(hPastMeta, ckey);        // the peer confirms it is on the Host's current save (lifts the load fence)
        pushInv("campR", ckey, 1, 35211); // stamped latest_kh=3302 while the host sits at kh=3302
        s2m_vault::host_set_timeline("campR", 1996, false);
        clearLogs();
        const bool gateDrops = !s2m_vault::host_env_player_snapshot(hPast, ckey, money, firstKh, latestKh);
        check(gateDrops && sawLog("vault.timeline act=gate_env") && sawLog("reason=future_kh"),
              "host_snapshot_envelope gates a client record stamped ahead of the loaded kh");

        // (d) Forward progress 1996 -> 2500 keeps normal persistence working.
        peerSync(hPastMeta, ckeyFwd);
        pushInv("campR", ckeyFwd, 2, 22120); // stamped at kh=1996
        check(s2m_vault::host_env_player_snapshot(hPast, ckeyFwd, money, firstKh, latestKh) && money == 22120,
              "a client record stamped at kh=1996 is visible at kh=1996");
        s2m_vault::host_set_timeline("campR", 2500, false);
        check(s2m_vault::host_env_player_snapshot(hAhead, ckeyFwd, money, firstKh, latestKh) && money == 22120,
              "forward progress to kh=2500 keeps the client record in the snapshot");
        const std::string gear = "V1|22120|100;I|1|AK74";
        s2m_vault::host_save_payload(0, hAhead, ckeyFwd, gear);
        s2m_vault::vault_flush_sync();
        s2m_vault::host_on_save(hAhead, unix_now_s() + 1000.0); // the save re-points H.curGuid to hAhead
        check(s2m_vault::host_load_payload(hAhead, ckeyFwd, out, src) && src == "exact" && out == gear,
              "forward save/load at kh=2500 persists and restores the client vault exactly");

        // ---------------------------------------------------------------------
        // The two contamination windows a rollback opens. A stale #VS I| (Client still on kh=3302) must
        // never be merged — neither while the Host timeline is unsettled nor after the rollback timeline is set
        // but before the Client has loaded that save — and the stream must resume once the peer confirms H.curGuid.
        // ---------------------------------------------------------------------
        const std::string hRoll = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";  // kh=1996 rollback target, no .nola_meta
        const std::string hNewer = "ffffffffffffffffffffffffffffffff"; // kh=1500 rollback target, no .nola_meta
        const std::string ckeyStale = "r14staleck";
        const std::string ckeyMod = "r14modonly";
        // #VS M| only touches player_mod_blobs, so the record keeps latest_kh=-1 (no usable timeline stamp).
        auto pushMod = [&](const std::string &cid, const std::string &who, uint64_t seq) {
            x0::Snap sn;
            G.vsConsumer("M|" + std::to_string(seq) + "|" + cid + "|" + who + "|0/1|AAECAwQF", sn, 0);
        };

        s2m_vault::host_on_load(hRoll);
        s2m_vault::host_set_timeline("campR", 1996, false);

        // (a) Unsettled timeline: load begins, kh unknown. The stale #VS I| must not be merged or stamped.
        clearLogs();
        s2m_vault::host_set_timeline("campR", -1, true);
        pushInv("campR", ckeyStale, 11, 41000);
        check(!s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh) &&
                  sawLog("vault.vs act=drop"),
              "#VS I| while hostLoadBusy/kh=-1 is dropped instead of stamped into H.shadow");
        s2m_vault::host_set_timeline("campR", 1996, false);

        // (a2) A record that carries no timeline stamp at all is never replayed into a save without .nola_meta.
        clearLogs();
        peerSync(hRoll, ckeyMod);
        pushMod("campR", ckeyMod, 12);
        check(!s2m_vault::host_env_player_snapshot(hRoll, ckeyMod, money, firstKh, latestKh) &&
                  sawLog("reason=unstamped_kh"),
              "host_snapshot_envelope drops an unstamped (latest_kh=-1) record when !metaExact");

        // (b) Fenced window: the rollback timeline is set, but this Client is still standing on the old save.
        clearLogs();
        G.nowS += 10.0; // past the drop-log rate limit so the trace below is observable
        s2m_vault::host_on_load(hNewer);
        s2m_vault::host_set_timeline("campR", 1500, false);
        pushInv("campR", ckeyStale, 13, 55000);
        check(!s2m_vault::host_env_player_snapshot(hNewer, ckeyStale, money, firstKh, latestKh) &&
                  sawLog("vault.vs_fence act=set") && sawLog("fenced=1"),
              "#VS I| after a rollback is dropped while the peer is fenced on the old save");

        // (c) The peer's confirm lifts the fence and the same (retried) stream merges normally.
        clearLogs();
        peerSync(hNewer, ckeyStale);
        pushInv("campR", ckeyStale, 13, 55000); // same seq the Client retries after its #VS tx timed out
        check(sawLog("vault.vs_fence act=clear") &&
                  s2m_vault::host_env_player_snapshot(hNewer, ckeyStale, money, firstKh, latestKh) && money == 55000 &&
                  latestKh == 1500,
              "the peer's #VB P confirm lifts the fence and its #VS I| merges again");

        // (d) A confirm naming another save must not lift the fence for the current one.
        clearLogs();
        G.nowS += 10.0;
        s2m_vault::host_on_load(hRoll);
        s2m_vault::host_set_timeline("campR", 1996, false);
        peerSync(hNewer, ckeyStale);
        pushInv("campR", ckeyStale, 14, 66000);
        check(!s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh) &&
                  sawLog("vault.vs_fence act=hold") && sawLog("why=guid_mismatch"),
              "a #VB P confirm for another save keeps the fence up");
        peerSync(hRoll, ckeyStale);
        pushInv("campR", ckeyStale, 14, 66000);
        check(s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh) && money == 66000,
              "the matching confirm lifts the fence and the retried #VS I| lands");

        // (f) Safety valve: a lost confirm expires instead of muting the peer's stream for the session.
        clearLogs();
        s2m_vault::host_on_load(hRoll);
        s2m_vault::host_set_timeline("campR", 1996, false);
        pushInv("campR", ckeyStale, 15, 77000); // fenced: dropped
        const bool stillFenced = !s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh);
        G.nowS += 301.0;
        G.vaultTick();
        pushInv("campR", ckeyStale, 15, 77000);
        check(stillFenced && sawLog("why=fence_timeout") &&
                  s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh) && money == 77000,
              "an unconfirmed fence expires instead of muting the peer forever");

        // (g) A #VB S upload naming H.curGuid is an equally valid confirm (covers a lost #VB P datagram).
        clearLogs();
        s2m_vault::host_on_load(hRoll);
        s2m_vault::host_set_timeline("campR", 1996, false);
        pushInv("campR", ckeyStale, 16, 88000); // fenced: dropped
        const bool fencedNoConfirm = !s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh);
        send_vb("S|21|" + hRoll + "|" + ckeyStale + "|0/1|V1|88000|100");
        pushInv("campR", ckeyStale, 16, 88000); // same retried seq now lands
        check(fencedNoConfirm && sawLog("why=peer_upload_guid") &&
                  s2m_vault::host_env_player_snapshot(hRoll, ckeyStale, money, firstKh, latestKh) && money == 88000,
              "a #VB S upload for H.curGuid lifts the fence without the #VB P confirm");
        // Later sections (11E post-shutdown re-load) read the Host store created above this block.
        G.saveApiDir = (root / "saved").string();
    }

    // Shutdown drain check (must come AFTER host_on_enqueue_save so CDC.work drains before verifying post-shutdown
    // direct mode!)
    if (auto *downs = &x0::hot::reg().downs; !downs->empty())
    {
        for (auto &fn : *downs)
            fn();
    }
    check(nola::threads::stats().vault_q.load() == 0, "shutdown: cloud_shutdown_worker drains cleanly");
    {
        const fs::path nolaSav = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta" /
                                 "nola_1234567890ABCDEF1234567890ABCDEF.sav";
        check(fs::exists(nolaSav) && fs::file_size(nolaSav) > 24,
              "11E-enqueue: host_on_enqueue_save writes Host\\NolaMeta\\nola_<hguid>.sav cleanly");
        std::string nolaBin;
        check(raw_read_all(nolaSav, nolaBin), "11E-enqueue-read: nola_<hguid>.sav readable");
        s2m_vault::meta::EnvEnvelope decEnv;
        bool hasModBlob = false;
        if (s2m_vault::meta::decode_envelope(
                std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(nolaBin.data()), nolaBin.size()), decEnv))
        {
            for (const auto &kv : decEnv.players)
                if (kv.second.player_mod_blobs.find("AAECAwQF") != std::string::npos)
                    hasModBlob = true;
        }
        check(hasModBlob, "11E-vs-mod-save: #VS M| persisted into NolaMeta player_mod_blobs");

        // Verify host_on_load restores empty dobj_broken AND hydrates shared_stash from NolaMeta
        decEnv.world.dobj_broken.clear();
        decEnv.world.shared_stash = "S1|test_stash_item=2\n";
        auto modBytes = s2m_vault::meta::encode_envelope(decEnv);
        raw_write_atomic(nolaSav, std::string_view(reinterpret_cast<const char *>(modBytes.data()), modBytes.size()));
        G.dobjRestoreCalls = 0;
        G.lastDobjRestored = {"stale"};
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        }
        s2m_vault::host_on_load("1234567890ABCDEF1234567890ABCDEF");
        bool sawMetaStashLoad = false;
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find("stash.host_load ok=1 src=nola_meta") != std::string::npos)
                    sawMetaStashLoad = true;
        }
        check(G.dobjRestoreCalls == 1 && G.lastDobjRestored.empty() && sawMetaStashLoad,
              "11E-meta-restore: host_on_load restores empty dobj_broken and hydrates shared_stash from NolaMeta");
        G.flagsI["sharedstash"] = 0;
    }

    // -------------------------------------------------------------------------
    // Save-watcher staleness guard: the load stamp and a .sav write time share one timebase
    // -------------------------------------------------------------------------
    reset_env(root / "r15time");
    {
        const fs::path rt = root / "r15time";
        G.saveApiDir = (rt / "saved").string();
        const fs::path hostData = rt / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data";
        fs::create_directories(hostData, ec);
        const std::string hLoad = "0102030405060708090a0b0c0d0e0f10";
        const std::string hNew = "1112131415161718191a1b1c1d1e1f20";
        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };
        auto sawLog = [&](const std::string &needle) {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find(needle) != std::string::npos)
                    return true;
            return false;
        };

        s2m_vault::host_on_load(hLoad);
        const double loadAt = s2m_vault::host_now_unix_sec();
        check(loadAt > 1.6e9 && loadAt < 2.2e9, "load-time: the load stamp is unix 1970 seconds");

        // A .sav the game wrote just after the load. Probing its mtime must land on the same epoch, otherwise the
        // staleness comparison can never hold and every genuine new save is rejected as stale.
        raw_write_atomic(hostData / (hNew + ".sav"), "SAV");
        const double wroteAt = s2m_vault::host_sav_file_time(hNew);
        check(wroteAt >= loadAt && wroteAt <= loadAt + 5.0,
              "load-time: a .sav write time is measured on the same unix epoch as the load stamp");

        clearLogs();
        s2m_vault::host_on_save(hNew); // no explicit time: probes the file just written
        check(!sawLog("reason=stale_mtime") && sawLog("vault.host_save save="),
              "load-time: a save written after the load is accepted, not rejected as stale");

        clearLogs();
        s2m_vault::host_on_save(hLoad, s2m_vault::host_now_unix_sec() - 10.0);
        check(sawLog("vault.host_save_skip reason=stale_mtime"),
              "load-time: a save written 10 s before the load is still rejected as stale");
    }

    // -------------------------------------------------------------------------
    // A lightweight #VS I| must not wipe the archived legacy V1 loadout
    // -------------------------------------------------------------------------
    reset_env(root / "r15legacy");
    {
        const fs::path rl = root / "r15legacy";
        G.saveApiDir = (rl / "saved").string();
        const fs::path hostMeta = rl / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        fs::create_directories(hostMeta, ec);
        const std::string ckey = "r15legacyck";
        const std::string hLoad = "31415926535897932384626433832795";
        const std::string gear = "V1|4242|100;I|1|AK74";
        // #VS I| upload straight into H.shadow (same wire form the Client emits; the periodic tick drops the
        // legacy payload from it).
        auto pushInv = [&](const std::string &cid, uint64_t seq, int64_t money) {
            s2m_vault::meta::EnvPlayer ep;
            ep.ckey = ckey;
            ep.money = money;
            std::vector<uint8_t> bin = s2m_vault::meta::encode_player_blob(ep);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            x0::Snap sn;
            G.vsConsumer("I|" + std::to_string(seq) + "|" + cid + "|" + ckey + "|0/1|" + b64, sn, 0);
        };

        s2m_vault::host_on_load(hLoad);
        s2m_vault::host_set_timeline("campL", 100, false);
        send_vb("P|1|" + hLoad + "|" + ckey); // the peer confirms the load, lifting the #VS fence
        s2m_vault::host_save_payload(0, hLoad, ckey, gear);
        std::string out, src;
        check(s2m_vault::host_load_payload(hLoad, ckey, out, src) && out == gear && src == "exact",
              "legacy-v1: the archival V1 loadout is served before any incremental update");

        pushInv("campL", 201, 4242);
        int64_t money = 0;
        int firstKh = -1, latestKh = -1;
        check(s2m_vault::host_env_player_snapshot(hLoad, ckey, money, firstKh, latestKh) && money == 4242,
              "legacy-v1: the lightweight #VS I| still merges its vitals into the shadow record");
        out.clear();
        src.clear();
        check(s2m_vault::host_load_payload(hLoad, ckey, out, src) && out == gear,
              "legacy-v1: the #VS I| keeps the archived V1 loadout instead of serving the Host's gear");
    }

    // -------------------------------------------------------------------------
    // A save made after a mod blob changed carries the newest blob: the save-time reply wins per class over an
    // older #VS M| stream blob, and a later periodic upload cannot take it back
    // -------------------------------------------------------------------------
    reset_env(root / "r16mods");
    {
        const fs::path rm = root / "r16mods";
        G.saveApiDir = (rm / "saved").string();
        const fs::path hostMeta = rm / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        fs::create_directories(hostMeta, ec);
        const std::string ckey = "r16modsck";
        const std::string hLoad = "17320508075688772935274463415059";
        const std::string pack = ";M|/Mod/BP_Pack.BP_Pack_C|bin|";
        auto pushMods = [&](uint64_t seq, const std::string &blobs) {
            std::string b64 = x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(blobs.data()), blobs.size());
            x0::Snap sn;
            G.vsConsumer("M|" + std::to_string(seq) + "|campQ|" + ckey + "|0/1|" + b64, sn, 0);
        };
        s2m_vault::host_on_load(hLoad);
        s2m_vault::host_set_timeline("campQ", 100, false);
        send_vb("P|1|" + hLoad + "|" + ckey);
        pushMods(1, pack + "AAAAAAAA");                     // the stream's blob from before the backpack changed
        s2m_vault::host_on_enqueue_save(hLoad, nullptr, 0); // the save being written opens its envelope slot
        s2m_vault::host_save_payload(
            0, hLoad, ckey, "V1|4242|100;M|/Mod/BP_Pack.BP_Pack_C|bin|BBBBBBBBBB;M|/Mod/Other.Other_C|bin|CCCC");
        const std::string afterReply = s2m_vault::host_env_player_mods(hLoad, ckey);
        check(afterReply.find(pack + "BBBBBBBBBB") != std::string::npos &&
                  afterReply.find("AAAAAAAA") == std::string::npos &&
                  afterReply.find(";M|/Mod/Other.Other_C|bin|CCCC") != std::string::npos,
              "mods-bind: a save-time reply replaces the older blob per class and adds new classes");
        s2m_vault::host_save_payload(0, "latest", ckey, "V1|4242|100;M|/Mod/BP_Pack.BP_Pack_C|bin|AAAAAAAA");
        check(s2m_vault::host_env_player_mods(hLoad, ckey) == afterReply,
              "mods-bind: a later periodic upload does not take the newer blob back");
        s2m_vault::vault_flush_sync();
    }

    // -------------------------------------------------------------------------
    // A campaign switch folds the default bucket into the named one: the archived V1 loadout survives
    // -------------------------------------------------------------------------
    reset_env(root / "r15migrate");
    {
        const fs::path rm = root / "r15migrate";
        G.saveApiDir = (rm / "saved").string();
        const fs::path hostMeta = rm / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        fs::create_directories(hostMeta, ec);
        const std::string ckey = "r15migrateck";
        const std::string hSeed = "16180339887498948482045868343656"; // names the campaign, no players
        const std::string hDef = "57721566490153286060651209008240";  // no campaign => default bucket
        const std::string gear = "V1|777|100;I|1|VSS";
        auto pushInv = [&](const std::string &cid, uint64_t seq, int64_t money) {
            s2m_vault::meta::EnvPlayer ep;
            ep.ckey = ckey;
            ep.money = money;
            std::vector<uint8_t> bin = s2m_vault::meta::encode_player_blob(ep);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            x0::Snap sn;
            G.vsConsumer("I|" + std::to_string(seq) + "|" + cid + "|" + ckey + "|0/1|" + b64, sn, 0);
        };
        auto writeMeta = [&](const std::string &hguid, const std::string &cid, bool withPlayer) {
            s2m_vault::meta::EnvEnvelope env;
            env.header.hguid = hguid;
            env.header.cid = cid;
            env.header.kh = 100;
            if (withPlayer)
            {
                s2m_vault::meta::EnvPlayer ep;
                ep.ckey = ckey;
                ep.money = 777;
                ep.first_kh = 100;
                ep.latest_kh = 100;
                ep.legacy_v1_payload = gear;
                env.players[ckey] = ep;
            }
            auto bytes = s2m_vault::meta::encode_envelope(env);
            raw_write_atomic(hostMeta / ("nola_" + hguid + ".sav"),
                             std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
        };

        // The campaign bucket starts as a lightweight record with no legacy payload of its own.
        writeMeta(hSeed, "campM", false);
        s2m_vault::host_on_load(hSeed);
        s2m_vault::host_set_timeline("campM", 100, false);
        send_vb("P|1|" + hSeed + "|" + ckey);
        pushInv("campM", 301, 111);

        // A save with no campaign archives the full V1 loadout under "default"; switching the timeline to the
        // named campaign folds that bucket in, and the destination record must not shadow it.
        writeMeta(hDef, "", true);
        s2m_vault::host_on_load(hDef);
        s2m_vault::host_set_timeline("campM", 100, false);
        std::string out, src;
        check(s2m_vault::host_load_payload(hDef, ckey, out, src) && out == gear,
              "legacy-v1: a bucket migration keeps the archived V1 loadout over the lightweight destination");
    }

    // -------------------------------------------------------------------------
    // A normal forward autosave must not fence #VS for the whole fence window
    // -------------------------------------------------------------------------
    reset_env(root / "r15fence");
    {
        const fs::path rf = root / "r15fence";
        G.saveApiDir = (rf / "saved").string();
        const std::string ckey = "r15fenceck";
        const std::string hLoad = "27182818284590452353602874713526";
        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };
        auto sawLog = [&](const std::string &needle) {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find(needle) != std::string::npos)
                    return true;
            return false;
        };
        auto pushInv = [&](const std::string &cid, uint64_t seq, int64_t money) {
            s2m_vault::meta::EnvPlayer ep;
            ep.ckey = ckey;
            ep.money = money;
            std::vector<uint8_t> bin = s2m_vault::meta::encode_player_blob(ep);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            x0::Snap sn;
            G.vsConsumer("I|" + std::to_string(seq) + "|" + cid + "|" + ckey + "|0/1|" + b64, sn, 0);
        };

        s2m_vault::host_on_load(hLoad);
        s2m_vault::host_set_timeline("campF", 400, false);
        send_vb("P|1|" + hLoad + "|" + ckey);

        // Autosave: the timeline goes busy with kh unknown and settles one step forward. No peer is reloaded, so
        // no #VB P confirm will ever arrive to lift a fence here.
        clearLogs();
        s2m_vault::host_set_timeline("campF", -1, true);
        s2m_vault::host_set_timeline("campF", 401, false);
        check(!sawLog("vault.vs_fence act=set"),
              "forward-autosave: busy=1 -> busy=0 does not fence #VS for the next 300 s");
        pushInv("campF", 402, 5151);
        int64_t money = 0;
        int firstKh = -1, latestKh = -1;
        check(s2m_vault::host_env_player_snapshot(hLoad, ckey, money, firstKh, latestKh) && money == 5151,
              "forward-autosave: the peer's next #VS I| merges immediately");

        // A real rewind still fences: that peer is still standing on the newer timeline.
        clearLogs();
        s2m_vault::host_set_timeline("campF", 300, false);
        check(sawLog("vault.vs_fence act=set why=timeline_rewind"),
              "rewind: a timeline rewind still fences #VS until the peer confirms the restored save");
    }

    // -------------------------------------------------------------------------
    // CDC base identity is a content digest of the raw bytes, not the reused save slot GUID
    // -------------------------------------------------------------------------
    reset_env(root / "r17cdc");
    {
        const fs::path rc = root / "r17cdc";
        G.saveApiDir = (rc / "saved").string();
        fs::create_directories(rc / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta", ec);
        G.oodleReady = true;
        G.modInit(); // an earlier shutdown test unregistered the RAM package builder; re-arm the module
        check(static_cast<bool>(G.sxBuilder), "cdc-id: the host RAM package builder is armed");
        const std::string hSlot = "c1bd020e4b5aed56cd3cc8b612b4f792";
        std::vector<uint8_t> rawOld(200000);
        uint32_t x = 12345u;
        for (auto &b : rawOld)
        {
            x = x * 1664525u + 1013904223u;
            b = static_cast<uint8_t>(x >> 24);
        }
        // Same slot, overwritten contents: an appended tail keeps every old chunk intact.
        std::vector<uint8_t> rawNew = rawOld;
        for (int i = 0; i < 5000; ++i)
            rawNew.push_back(static_cast<uint8_t>(i));
        std::vector<uint8_t> rawStale(198000);
        x = 999u;
        for (auto &b : rawStale)
        {
            x = x * 1664525u + 1013904223u;
            b = static_cast<uint8_t>(x >> 24);
        }
        const std::string cidOld = nola::cdc::content_id(rawOld);
        const std::string cidNew = nola::cdc::content_id(rawNew);
        const std::string cidStale = nola::cdc::content_id(rawStale);
        auto hex32 = [](const std::string &s) {
            if (s.size() != 32)
                return false;
            for (char c : s)
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
                    return false;
            return true;
        };
        check(hex32(cidOld) && hex32(cidNew) && hex32(cidStale) && cidOld != cidNew && cidOld != cidStale,
              "cdc-id: distinct raw payloads over one reused slot GUID carry distinct 32-hex content ids");
        check(nola::cdc::content_id(std::span<const uint8_t>()).empty(), "cdc-id: an empty base has no id");

        std::string qlog;
        for (int i = 0; i < 8; ++i)
            qlog += std::to_string(i) + "\tE" + std::to_string(i) + "\n";
        raw_write_atomic(rc / "bridge" / "quest_log.txt", qlog);
        // The game's autosave ring overwrites the slot in place: both payloads stay in the host ring.
        s2m_vault::host_on_enqueue_save(hSlot, rawOld.data(), rawOld.size());
        s2m_vault::host_on_enqueue_save(hSlot, rawNew.data(), rawNew.size());
        s2m_vault::host_set_timeline("campCdc", 8, false);

        std::string pkg;
        bool built = false;
        for (int i = 0; i < 800 && !built; ++i)
        {
            pkg.clear();
            built = G.sxBuilder && G.sxBuilder("wid1", cidOld, pkg) && pkg.rfind("NOLA_CDC1", 0) == 0;
            if (!built)
                Sleep(5);
        }
        check(built, "cdc-id: the host serves a FastCDC package once the index drain settles");

        auto lastBuild = [&]() {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (auto it = G.logs.rbegin(); it != G.logs.rend(); ++it)
                if (it->find("vault.cdc_build") != std::string::npos)
                    return *it;
            return std::string();
        };
        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };

        clearLogs();
        std::string pkgHit;
        check(G.sxBuilder("wid2", cidOld, pkgHit) && pkgHit.rfind("NOLA_CDC1", 0) == 0,
              "cdc-id: a client base that matches a ring entry yields a delta package");
        const std::string lbHit = lastBuild();
        check(lbHit.find(" base=-") == std::string::npos && lbHit.find("hits=0 ") == std::string::npos,
              "cdc-id: the matching content digest hits base chunks");

        clearLogs();
        std::string pkgMiss;
        check(G.sxBuilder("wid3", cidStale, pkgMiss) && pkgMiss.rfind("NOLA_CDC1", 0) == 0,
              "cdc-id: a stale cache digest still gets a package");
        const std::string lbMiss = lastBuild();
        check(lbMiss.find(" base=-") != std::string::npos && lbMiss.find("hits=0 ") != std::string::npos,
              "cdc-id: a stale content digest misses the ring and falls back to a full literal delta");

        clearLogs();
        std::string pkgLegacy;
        check(G.sxBuilder("wid4", hSlot, pkgLegacy) && pkgLegacy.rfind("NOLA_CDC1", 0) == 0,
              "cdc-id: a legacy slot-GUID base still gets a package");
        check(lastBuild().find(" base=-") != std::string::npos,
              "cdc-id: a legacy slot-GUID base never matches a reused ring slot");

        // Identical base (same content digest as the target): a zero-literal copy-all delta that decodes exactly.
        clearLogs();
        std::string pkgSame;
        check(G.sxBuilder("wid5", cidNew, pkgSame) && pkgSame.rfind("NOLA_CDC1", 0) == 0,
              "cdc-same: an identical base still gets a package");
        check(lastBuild().find(" same_cid=1 ") != std::string::npos &&
                  lastBuild().find(" lit_b=0 ") != std::string::npos,
              "cdc-same: an identical content digest short-circuits to zero literals");
        const std::span<const uint8_t> samePkg(reinterpret_cast<const uint8_t *>(pkgSame.data()), pkgSame.size());
        std::span<const uint8_t> sameFields;
        const bool sameUnpacked = pkgSame.size() > 9 && ::nola::tlv::unpack_frame(samePkg.subspan(9), sameFields);
        std::span<const uint8_t> sameDelta;
        ::nola::tlv::Reader sameReader(sameFields);
        uint16_t sameTag = 0;
        std::span<const uint8_t> sameVal;
        while (sameReader.next(sameTag, sameVal))
            if (sameTag == s2m_vault::meta::kPkgDeltas)
                sameDelta = sameVal;
        std::vector<uint8_t> sameRaw;
        std::string sameErr;
        const bool sameDecoded = nola::cdc::decode_delta(sameDelta, rawNew, cidNew, nullptr, sameRaw, &sameErr);
        check(sameUnpacked && !sameDelta.empty() && sameDelta.size() < 256 && sameDecoded && sameRaw == rawNew,
              "cdc-same: the zero-literal delta is a few hundred bytes and rebuilds the target byte-for-byte");

        // Client side: the disk cache is the previous raw save; its digest identifies the base.
        G.isHost = false;
        G.isClient = true;
        const fs::path bridge = rc / "bridge";

        std::string outRaw, err;
        std::string hguidOut, cidOut, apOut;
        bool hasPos = false;
        double pos[3] = {0.0, 0.0, 0.0};
        int hs = 0, kh = 0;

        // Start from no cached base: a package built against an unknown base fails and purges any RAM cache a
        // previous step left behind.
        std::vector<uint8_t> mmTarget(64, 0x5a);
        auto mmBase = nola::cdc::build_index("11111111111111111111111111111111", mmTarget);
        mmBase.contentId = "00ff00ff00ff00ff00ff00ff00ff00ff";
        auto mmTargetIdx = nola::cdc::build_index("11111111111111111111111111111111", mmTarget);
        nola::cdc::Codec mmCodec;
        mmCodec.enc = [](const std::string &raw, std::string &stream, std::string &) {
            stream = raw;
            return true;
        };
        mmCodec.dec = [](const std::string &stream, uint32_t, std::string &raw, std::string &) {
            raw = stream;
            return true;
        };
        std::vector<uint8_t> mmFrame;
        (void)nola::cdc::encode_delta(mmTargetIdx, &mmBase, &mmCodec, mmFrame);
        ::nola::tlv::Writer mmw;
        mmw.write_i32(s2m_vault::meta::kPkgKh, 0);
        mmw.write_span(s2m_vault::meta::kPkgDeltas, mmFrame);
        const std::vector<uint8_t> mmBody = ::nola::tlv::pack_frame(mmw.bytes());
        std::string mismatchPkg("NOLA_CDC1", 9);
        mismatchPkg.append(reinterpret_cast<const char *>(mmBody.data()), mmBody.size());
        const bool okMismatch =
            s2m_vault::client_take_raw_world(mismatchPkg, hguidOut, cidOut, hs, kh, apOut, hasPos, pos, outRaw, err);
        check(!okMismatch, "cdc-recv: a package built against an unknown base is rejected");

        raw_write_atomic(bridge / "wp_raw_cache.hguid", hSlot + "\n");
        raw_write_atomic(bridge / "wp_raw_cache.bin",
                         std::string(reinterpret_cast<const char *>(rawStale.data()), rawStale.size()));
        check(s2m_vault::client_cdc_base_hguid() == cidStale,
              "cdc-id: a pre-existing disk cache self-heals into its content digest");

        clearLogs();
        const bool okStale =
            s2m_vault::client_take_raw_world(pkgHit, hguidOut, cidOut, hs, kh, apOut, hasPos, pos, outRaw, err);
        check(!okStale && !fs::exists(bridge / "wp_raw_cache.bin") && !fs::exists(bridge / "wp_raw_cache.hguid"),
              "cdc-recv: a decode failure purges the cached base from RAM and disk");
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            bool purge = false;
            for (const auto &l : G.logs)
                if (l.find("vault.cdc_recv ok=0") != std::string::npos &&
                    l.find("act=purge_cache") != std::string::npos)
                    purge = true;
            check(purge, "cdc-recv: the purge is logged");
            bool wantLogged = false;
            for (const auto &l : G.logs)
                if (l.find("vault.cdc_recv ok=0") != std::string::npos &&
                    l.find("base_cid=" + cidStale) != std::string::npos &&
                    l.find("want_cid=" + cidOld) != std::string::npos)
                    wantLogged = true;
            check(wantLogged, "cdc-recv: the purge line names the cached base and the base the package wants");
        }

        raw_write_atomic(bridge / "wp_raw_cache.bin",
                         std::string(reinterpret_cast<const char *>(rawOld.data()), rawOld.size()));
        check(s2m_vault::client_cdc_base_hguid() == cidOld,
              "cdc-recv: the disk cache re-seeds the matching base after a purge");
        outRaw.clear();
        err.clear();
        const bool okBase =
            s2m_vault::client_take_raw_world(pkgHit, hguidOut, cidOut, hs, kh, apOut, hasPos, pos, outRaw, err);
        const std::string rawNewStr(reinterpret_cast<const char *>(rawNew.data()), rawNew.size());
        check(okBase && outRaw == rawNewStr, "cdc-recv: decoding against the matching base reconstructs the raw save");
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            bool applied = false;
            for (const auto &l : G.logs)
                if (l.find("vault.cdc_recv ok=1") != std::string::npos &&
                    l.find("base_cid=" + cidOld) != std::string::npos &&
                    l.find("want_cid=" + cidOld) != std::string::npos && l.find("act=apply") != std::string::npos)
                    applied = true;
            check(applied, "cdc-recv: the applied decode logs the matching base and want CIDs");
        }
        check(s2m_vault::client_cdc_base_hguid() == cidNew,
              "cdc-recv: the received save becomes the next content-id base");
    }

    // -------------------------------------------------------------------------
    // vault.meta_load rebases the host timeline kh before any forward save publishes it
    // -------------------------------------------------------------------------
    reset_env(root / "r17kh");
    {
        const fs::path rk = root / "r17kh";
        G.saveApiDir = (rk / "saved").string();
        const fs::path metaDir = rk / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        fs::create_directories(metaDir, ec);
        const std::string ckey = "r17khck0123456789";
        const std::string hLoad = "c1bd020e4b5aed56cd3cc8b612b4f792";
        const std::string hFwd = "2b9d13e0a1b2c3d4e5f60718293a4b5c";
        const std::string hOther = "03a1b2c3d4e5f60718293a4b5c6d7e8f";
        auto mkLog = [](int n) {
            std::string s;
            for (int i = 0; i < n; ++i)
            {
                s += std::to_string(i);
                s += '\t';
                s += 'E';
                s += std::to_string(i);
                s += '\n';
            }
            return s;
        };
        const std::string staleLog = mkLog(3904);
        const std::string metaLog = mkLog(3356);
        raw_write_atomic(rk / "bridge" / "quest_log.txt", staleLog);
        // The save watcher publishes the stale on-disk count before the load unpacks the save.
        s2m_vault::host_set_timeline("campKh", 3904, false);

        s2m_vault::meta::EnvEnvelope env;
        env.header.hguid = hLoad;
        env.header.cid = "campKh";
        env.header.kh = 3356;
        env.world.quest_log = metaLog;
        s2m_vault::meta::EnvPlayer ep;
        ep.ckey = ckey;
        ep.first_kh = 3356;
        ep.latest_kh = 3904; // stamped with the stale pre-load kh
        ep.money = 202725;
        ep.legacy_v1_payload = "V1|3370|200;I|1|VSS";
        env.players[ckey] = ep;
        const auto bytes = s2m_vault::meta::encode_envelope(env);
        raw_write_atomic(metaDir / ("nola_" + hLoad + ".sav"),
                         std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()));

        auto clearLogs = [&] {
            std::lock_guard<std::mutex> lk(G.logMu);
            G.logs.clear();
        };
        clearLogs();
        s2m_vault::host_on_load(hLoad);
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            bool sawMeta = false, sawKh = false;
            for (const auto &l : G.logs)
                if (l.find("vault.meta_load ok=1") != std::string::npos)
                {
                    sawMeta = true;
                    sawKh = l.find("kh=3356") != std::string::npos;
                }
            check(sawMeta && sawKh, "meta-kh: vault.meta_load publishes the envelope's own event count");
        }
        std::string bridgeLog;
        check(raw_read_all(rk / "bridge" / "quest_log.txt", bridgeLog) && bridgeLog == metaLog,
              "meta-kh: the load writes the envelope's quest_log over the stale file");

        // A forward autosave one step past the loaded timeline must not look like a rewind.
        G.logs.clear();
        s2m_vault::host_set_timeline("campKh", -1, true);
        s2m_vault::host_set_timeline("campKh", 3370, false);
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            bool rewound = false;
            for (const auto &l : G.logs)
                if (l.find("vault.vs_fence act=set") != std::string::npos &&
                    l.find("why=timeline_rewind") != std::string::npos)
                    rewound = true;
            check(!rewound, "meta-kh: the first forward save after a load never trips timeline_rewind");
        }

        // The forward autosave lands in a new slot while the loaded shadow still belongs to hLoad.
        s2m_vault::host_on_enqueue_save(hFwd, nullptr, 0);
        s2m_vault::host_set_timeline("campKh", 3383, false);
        std::string out, src;
        clearLogs();
        const bool served = s2m_vault::host_load_payload(hOther, ckey, out, src);
        check(served && src == "latest" && out == ep.legacy_v1_payload,
              "meta-kh: the peer's real V1 loadout is served on the forward timeline, not pre_client_clone");
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            bool gated = false;
            for (const auto &l : G.logs)
                if (l.find("vault.timeline act=gate") != std::string::npos)
                    gated = true;
            check(!gated, "meta-kh: no past_latest_kh gate fires against the stale high-water mark");
        }
    }

    // -------------------------------------------------------------------------
    // Client kh: a client reports the kh of the save it loaded, never the Host's timeline; a role change resets it
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        check(s2m_vault::client_loaded_kh() == -1, "client-kh: a client reports -1 before any save is loaded");
        s2m_vault::host_set_timeline("campK", 9, false);
        check(s2m_vault::client_loaded_kh() == -1, "client-kh: the Host timeline does not leak into a client's kh");
        s2m_vault::client_on_host_save_loaded("44444444444444444444444444444444", 0, 7);
        check(s2m_vault::client_loaded_kh() == 7, "client-kh: a client reports the kh of the save it loaded");
        check(s2m_vault::client_loaded_gen() == 1, "client-kh: loading a non-negative kh bumps client_loaded_gen once");
        G.roleCb("host", "client");
        check(s2m_vault::client_loaded_kh() == -1 && s2m_vault::client_loaded_gen() == 0,
              "client-kh: a role change resets the loaded kh to -1 and gen to 0");

        // Narrow kh stamp with both hostinvsave=0 and sharedstash=0: records kh and bumps gen without vault/stash.
        G.flagsI["hostinvsave"] = 0;
        G.flagsI["sharedstash"] = 0;
        G.logs.clear();
        s2m_vault::client_note_loaded_kh(42);
        check(s2m_vault::client_loaded_kh() == 42 && s2m_vault::client_loaded_gen() == 1,
              "client-kh: narrow stamp records kh and bumps gen with vault and stash flags off");
        check(!s2m_vault::client_hydration_busy() && !s2m_vault::client_restore_pending(),
              "client-kh: narrow stamp does not arm vault restore or hydration");
        bool sawStashPull = false;
        for (const auto &l : G.logs)
            if (l.find("stash.pull") != std::string::npos || l.find("vault.restore") != std::string::npos)
                sawStashPull = true;
        check(!sawStashPull, "client-kh: narrow stamp never arms stash pull or vault restore");
        s2m_vault::client_note_loaded_kh(42);
        check(s2m_vault::client_loaded_kh() == 42 && s2m_vault::client_loaded_gen() == 2,
              "client-kh: repeating the same kh still bumps client_loaded_gen");
        s2m_vault::client_note_loaded_kh(-5);
        check(s2m_vault::client_loaded_kh() == -1 && s2m_vault::client_loaded_gen() == 2,
              "client-kh: negative kh clamps to -1 without bumping client_loaded_gen");
        G.isClient = false;
        G.isHost = true;
        s2m_vault::client_note_loaded_kh(99);
        check(s2m_vault::client_loaded_gen() == 0, "client-kh: host role ignores client_note_loaded_kh");
        G.flagsI["hostinvsave"] = 1;
    }

    // -------------------------------------------------------------------------
    // Clean-save rollback: the empty ledger is mirrored, so a stale future-timeline mirror is never restored over it
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        const fs::path nolaDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        const std::string gClean = "ABABABABABABABABABABABABABABABAB";
        G.saveApiDir = (root / "saved").string();
        fs::create_directories(nolaDir, ec);
        s2m_vault::meta::EnvEnvelope clean;
        clean.header.cid = "campClean";
        clean.header.kh = 3;
        const auto blob = s2m_vault::meta::encode_envelope(clean);
        raw_write_atomic(nolaDir / ("nola_" + gClean + ".sav"),
                         std::string_view(reinterpret_cast<const char *>(blob.data()), blob.size()));
        raw_write_atomic(nolaDir / "taken.sav", "loot_future\r\n");
        raw_write_atomic(root / "bridge" / "taken.txt", "loot_future\r\n");
        s2m_vault::host_on_load(gClean);
        s2m_vault::vault_flush_sync();
        std::string got;
        check(raw_read_all(root / "bridge" / "taken.txt", got) && got.empty(),
              "rollback-mirror: the clean save empties the bridge taken.txt");
        check(raw_read_all(nolaDir / "taken.sav", got) && got.empty(),
              "rollback-mirror: the empty ledger overwrites the stale future mirror");
        s2m_vault::cloud::restore_from_mirror(root / "bridge", nolaDir);
        check(raw_read_all(root / "bridge" / "taken.txt", got) && got.empty(),
              "rollback-mirror: restore_from_mirror does not resurrect future loot");
    }

    // -------------------------------------------------------------------------
    // Mirror restore: a 0-byte bridge ledger is rewritten even when its mtime is newer than the mirror's
    // -------------------------------------------------------------------------
    {
        const fs::path mirror = root / "restore_meta";
        const fs::path bridge = root / "restore_bridge";
        fs::create_directories(mirror, ec);
        fs::create_directories(bridge, ec);
        raw_write_atomic(mirror / "taken.sav", "loot_A\r\n");
        raw_write_atomic(bridge / "taken.txt", "");
        const auto t = fs::file_time_type::clock::now();
        fs::last_write_time(mirror / "taken.sav", t - std::chrono::hours(1), ec);
        fs::last_write_time(bridge / "taken.txt", t, ec);
        const auto rep = s2m_vault::cloud::restore_from_mirror(bridge, mirror);
        std::string got;
        check(rep.restored == 1 && raw_read_all(bridge / "taken.txt", got) && got == "loot_A\r\n",
              "restore: a 0-byte bridge ledger is rewritten from a non-empty mirror despite a newer mtime");

        raw_write_atomic(bridge / "taken.txt", "newer_local\r\n");
        fs::last_write_time(bridge / "taken.txt", t, ec);
        const auto rep2 = s2m_vault::cloud::restore_from_mirror(bridge, mirror);
        check(rep2.restored == 0 && raw_read_all(bridge / "taken.txt", got) && got == "newer_local\r\n",
              "restore: a non-empty bridge ledger newer than the mirror is left alone");
    }

    // -------------------------------------------------------------------------
    // Frame order: restore frames (K| P| G|) and the stash push ack (TK|) go ahead of the periodic S| backup
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        G.flagsI["sharedstash"] = 1;
        const std::string g = "1234567890abcdef1234567890abcdef";
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = false;
        s2m_vault::client_on_host_save_loaded(g, 0, 1);
        G.mockPawnReady = true;
        s2x_is::Inst med;
        med.st.sid = "Medkit";
        med.n = 2;
        G.mockPawnItems = {med};
        G.nowS += 1.0;
        G.vaultTick();
        G.nowS += 1.0;
        G.vaultTick();
        const std::string gReq = G.vbProducer();
        size_t b1 = gReq.find('|');
        size_t b2 = (b1 != std::string::npos) ? gReq.find('|', b1 + 1) : std::string::npos;
        const std::string seq =
            (b1 != std::string::npos && b2 != std::string::npos) ? gReq.substr(b1 + 1, b2 - b1 - 1) : std::string("1");
        x0::Snap sn;
        G.vaConsumer("SR|301|0/2|abc", sn); // a stash push with 1 of 2 chunks in: TK| is due
        check(G.vbProducer().rfind("G|", 0) == 0, "vb-order: the restore request G| goes ahead of a pending TK|");
        G.vaConsumer("E|" + seq + "|" + g, sn);
        check(G.vbProducer().rfind("K|", 0) == 0, "vb-order: the restore ACK K| goes ahead of a pending TK|");
        G.nowS += 1.6;
        check(G.vbProducer().rfind("P|", 0) == 0, "vb-order: the P| confirm goes ahead of a pending TK|");
        G.nowS += 0.5;
        check(G.vbProducer().rfind("TK|301|0", 0) == 0, "vb-order: TK| is emitted once the restore confirms expire");
        G.vaConsumer("Q|201|latest", sn);
        check(G.vbProducer().rfind("TK|301|0", 0) == 0, "vb-order: a pending TK| goes ahead of the periodic S| backup");
        G.vaConsumer("SR|301|1/2|def", sn); // completes the push; TK| keeps its ack window
        check(G.vbProducer().rfind("TK|301|1", 0) == 0, "vb-order: the TK| ack window still goes ahead of S|");
        G.nowS += 1.6;
        check(G.vbProducer().rfind("S|201|latest|", 0) == 0, "vb-order: S| goes out once the TK| ack window closes");
    }

    // A synced client closes an edited shared stash: exactly one stash upload of about `items` records starts.
    auto start_stash_upload = [&](int items) {
        reset_env(root);
        vault_clear_logs();
        G.flagsI["sharedstash"] = 1;
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = true;
        G.mockPawnItems.clear();
        for (int i = 0; i < items; ++i)
        {
            s2x_is::Inst it;
            it.uid = 1000u + static_cast<uint32_t>(i);
            it.n = i + 1;
            it.st.sid = "Medkit";
            G.mockPawnItems.push_back(it);
        }
        x0::Snap sn;
        G.ssConsumer("1|5|1", sn);       // we (pid 1) hold the commit lock at the stamped ver 5
        G.vaConsumer("SR|5|0/1|S1", sn); // a complete cached stash at ver 5: the client is synced
        G.stashOpen = true;
        G.nowS += 1.0;
        G.vaultTick(); // opens: applies ver 5 and captures the baseline
        s2x_is::Inst extra;
        extra.uid = 2000u;
        extra.n = 1;
        extra.st.sid = "Bandage";
        G.mockPawnItems.push_back(extra);
        G.nowS += 0.5;
        G.vaultTick(); // the 0.25 s poll refreshes the live snapshot
        G.stashOpen = false;
        vault_clear_logs();
        G.vaultTick(); // close: the edited snapshot is uploaded
    };

    // -------------------------------------------------------------------------
    // Stash upload retry: a transport timeout re-sends the snapshot once; lock or version conflicts never retry
    // -------------------------------------------------------------------------
    start_stash_upload(4);
    check(vault_log_count("stash.upload act=start") == 1,
          "stash-retry: closing an edited shared stash starts one upload");
    G.nowS += 26.0;
    G.vaultTick();
    check(vault_log_count("stash.upload act=start") == 2 && vault_log_count("stash.upload ok=0 why=timeout") == 1 &&
              vault_log_has("retry=1"),
          "stash-retry: a transport timeout re-sends the snapshot once");
    G.nowS += 26.0;
    G.vaultTick();
    check(vault_log_count("stash.upload act=start") == 2 && vault_log_count("stash.upload ok=0 why=timeout") == 2,
          "stash-retry: the second transport timeout gives up without another send");

    start_stash_upload(4);
    x0::Snap ss;
    G.ssConsumer("1|7|1", ss); // the Host stamps ver 7 while we (pid 1) hold the lock: a version conflict
    G.nowS += 0.5;
    G.vaultTick();
    check(vault_log_count("stash.upload ok=0 why=ver_stale") == 1 && vault_log_count("stash.upload act=start") == 1,
          "stash-retry: a version conflict discards the upload and never retries");

    start_stash_upload(4);
    G.ssConsumer("2|5|1", ss); // another peer holds the commit lock: a lock conflict
    G.nowS += 0.5;
    G.vaultTick();
    check(vault_log_count("stash.upload ok=0 why=lock_lost") == 1 && vault_log_count("stash.upload act=start") == 1,
          "stash-retry: a lost lock discards the upload and never retries");

    start_stash_upload(4);
    G.ssConsumer("-1|0|0", ss); // the Host released the commit lock we were uploading under (holder -1)
    G.nowS += 0.5;
    G.vaultTick();
    check(vault_log_count("stash.upload ok=0 why=lock_lost") == 1 && vault_log_count("stash.upload act=start") == 1,
          "stash-retry: a Host that released the lock (holder -1) discards the upload and never retries");

    // -------------------------------------------------------------------------
    // ChunkTx timers: the 18 s client idle timeout restarts only on a new chunk index; 90 s is an absolute cap
    // -------------------------------------------------------------------------
    x0::Snap ta;
    start_stash_upload(200);
    const std::string progId = std::to_string(vault_log_u64("stash.upload act=start", "seq="));
    check(vault_log_u64("stash.upload act=start", "chunks=") >= 6,
          "chunk-timers: the fixture upload spans at least 6 chunks");
    for (int idx = 0; idx < 3; ++idx)
    {
        G.nowS += 10.0;
        G.vaultTick();
        G.vaConsumer("TA|" + progId + "|" + std::to_string(idx), ta);
    }
    check(vault_log_count("stash.upload ok=0") == 0 && G.vbProducer().rfind("TS|" + progId + "|", 0) == 0,
          "chunk-timers: new-chunk acks keep the upload alive past the 18 s idle limit");
    G.vaConsumer("Q|901|latest", ta); // a periodic inventory backup is due as well
    check(G.vbProducer().rfind("TS|" + progId + "|", 0) == 0,
          "vb-order: a pending TS| goes ahead of the periodic S| backup");

    start_stash_upload(200);
    const std::string dupId = std::to_string(vault_log_u64("stash.upload act=start", "seq="));
    G.nowS += 10.0;
    G.vaultTick();
    G.vaConsumer("TA|" + dupId + "|0", ta); // the only new chunk: the idle timer restarts at +10 s
    G.nowS += 10.0;
    G.vaultTick();
    G.vaConsumer("TA|" + dupId + "|0", ta); // duplicate at +20 s
    G.nowS += 5.0;
    G.vaultTick();
    G.vaConsumer("TA|" + dupId + "|0", ta); // duplicate at +25 s
    check(vault_log_count("stash.upload ok=0") == 0, "chunk-timers: duplicate acks do not refresh the 18 s idle timer");
    G.nowS += 6.0;
    G.vaultTick(); // +31 s: 21 s after the last new chunk
    check(vault_log_count("stash.upload ok=0 why=timeout") >= 1,
          "chunk-timers: the idle timer fires 18 s after the last new chunk");

    start_stash_upload(200);
    const std::string capId = std::to_string(vault_log_u64("stash.upload act=start", "seq="));
    check(vault_log_u64("stash.upload act=start", "chunks=") >= 10,
          "chunk-timers: the cap fixture upload spans at least 10 chunks");
    for (int idx = 0; idx < 9; ++idx)
    {
        G.nowS += 10.0;
        G.vaultTick();
        G.vaConsumer("TA|" + capId + "|" + std::to_string(idx), ta);
    }
    check(vault_log_count("stash.upload ok=0") == 0,
          "chunk-timers: a new chunk every 10 s is not cut before the 90 s cap");
    G.nowS += 10.0;
    G.vaultTick(); // +100 s: 90 s since the upload began, only 10 s since the last new chunk
    check(vault_log_count("stash.upload ok=0 why=timeout") == 1,
          "chunk-timers: continuous progress still aborts at the 90 s absolute cap");
    G.stashOpen = false;

    // -------------------------------------------------------------------------
    // Host commit lock: the 28 s idle timer restarts only on a new TS| chunk; 90 s caps the whole commit
    // -------------------------------------------------------------------------
    auto host_commit_begin = [&](uint64_t seq) {
        reset_env(root);
        G.flagsI["sharedstash"] = 1;
        G.nowS += 200.0;
        G.vaultTick(); // a lock left behind by an earlier block times out first
        // The Host stash needs a baseline (one Host open) before a client may take the lock.
        s2m_vault::host_on_load("5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A");
        G.mockPawnReady = true;
        G.mockPawnItems.clear();
        G.stashOpen = true;
        G.nowS += 1.0;
        G.vaultTick();
        G.stashOpen = false;
        G.nowS += 1.0;
        G.vaultTick();
        vault_clear_logs();
        x0::Snap sc;
        G.scConsumer("1|" + std::to_string(seq) + "|1", sc, 0); // mode 1: the client asks for the commit lock
        G.scConsumer("2|" + std::to_string(seq), sc, 0);        // mode 2: the commit starts (Syncing)
    };

    host_commit_begin(7);
    send_vb("TS|7|0/20|aaa"); // new chunk: the idle timer starts
    G.nowS += 10.0;
    G.vaultTick();
    send_vb("TS|7|0/20|aaa"); // duplicate: must not refresh the timer
    G.nowS += 10.0;
    G.vaultTick();
    send_vb("TS|7|0/20|aaa"); // duplicate
    check(!vault_log_has("stash.lock act=release"),
          "host-lock: the commit lock survives while its last new chunk is 20 s old");
    G.nowS += 9.0;
    G.vaultTick(); // 29 s since the last new chunk
    check(vault_log_has("stash.lock act=release why=commit_idle_28s"),
          "host-lock: duplicate TS| chunks do not refresh the 28 s idle timer");

    host_commit_begin(8);
    send_vb("TS|8|0/20|aaa");
    for (int idx = 1; idx <= 8; ++idx)
    {
        G.nowS += 10.0;
        G.vaultTick();
        send_vb("TS|8|" + std::to_string(idx) + "/20|aaa");
    }
    check(!vault_log_has("stash.lock act=release"),
          "host-lock: a new chunk every 10 s keeps the commit lock past 28 s");
    G.nowS += 11.0;
    G.vaultTick(); // 91 s since the commit started, 11 s since the last new chunk
    check(vault_log_has("stash.lock act=release why=commit_abs_90s"),
          "host-lock: continuous progress still ends at the 90 s absolute cap");

    // A retry under a new seq continues the same commit: it must not restart the 90 s cap
    host_commit_begin(12);
    send_vb("TS|12|0/20|aaa");
    for (int idx = 1; idx <= 7; ++idx)
    {
        G.nowS += 10.0;
        G.vaultTick();
        send_vb("TS|12|" + std::to_string(idx) + "/20|aaa");
    }
    x0::Snap sc12;
    G.scConsumer("2|13", sc12, 0); // the Client retries the commit under a new seq at +70 s
    G.nowS += 21.0;
    G.vaultTick(); // 91 s since the commit began, 21 s since the retry
    check(vault_log_has("stash.lock act=release why=commit_abs_90s"),
          "host-lock: a retry under a new seq does not restart the 90 s cap");

    G.flagsI["sharedstash"] = 0;

    // -------------------------------------------------------------------------
    // Shared stash safety: Host baseline, backup before a wipe, payload lineage, lossless apply, final capture
    // -------------------------------------------------------------------------
    {
        const std::string sg = "5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A";
        const fs::path metaDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        const fs::path bakFile = metaDir / ("nola_stash_bak_" + sg + ".txt");
        x0::Snap sc, sn;

        auto mkItem = [](uint32_t uid, long long n, const char *sid) {
            s2x_is::Inst it;
            it.uid = uid;
            it.n = n;
            it.st.sid = sid;
            return it;
        };
        auto hasItem = [&](const char *sid) {
            for (const auto &it : G.mockPawnItems)
                if (it.st.sid == sid)
                    return true;
            return false;
        };
        auto ssState = [&] { return G.ssProducer ? G.ssProducer() : std::string("<none>"); };
        auto tick = [&](double dt) {
            G.nowS += dt;
            G.vaultTick();
        };
        auto stashUiMsgs = [&] {
            int n = 0;
            for (const auto &m : G.uiMsgs)
                if (m == "stash")
                    ++n;
            return n;
        };
        // A fresh Host save, optionally carrying a shared stash payload in its NolaMeta envelope.
        auto hostStash = [&](const char *payload, bool hostBase) {
            reset_env(root);
            G.saveApiDir = (root / "saved").string();
            fs::create_directories(metaDir, ec);
            if (payload)
            {
                s2m_vault::meta::EnvEnvelope e;
                e.world.shared_stash = payload;
                e.world.stash_host_base = hostBase;
                const auto bytes = s2m_vault::meta::encode_envelope(e);
                raw_write_atomic(metaDir / ("nola_" + sg + ".sav"),
                                 std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
            }
            G.flagsI["sharedstash"] = 1;
            G.mockPawnReady = true;
            G.containerLive = true;
            G.stashOpen = false;
            G.mockPawnItems.clear();
            G.createdItems.clear();
            G.failCreateSids.clear();
            G.rejectSids.clear();
            G.onRemove = nullptr;
            G.uiMsgs.clear();
            tick(10.0);
            s2m_vault::host_on_load(sg);
            vault_clear_logs();
        };

        // 1. Host never captured: a client commit with ver==0 is denied the lock and cannot replace the stash.
        hostStash(nullptr, false);
        G.scConsumer("1|7|0", sc, 0);
        send_vb("TS|7|0/1|S1;1|Medkit");
        check(vault_log_has("stash.lock act=deny why=host_uncaptured") && !vault_log_has("stash.lock act=acquire") &&
                  ssState() == "-1|0|0|0",
              "stash-baseline: a client commit while the Host stash is uncaptured is denied and replaces nothing");
        G.scConsumer("3", sc, 0);
        check(stashUiMsgs() == 1, "stash-baseline: the Host gets the open-it-once hint exactly once");
        // The Host opens the stash once: its container becomes the ver 1 baseline and a client lock is granted.
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        G.stashOpen = false;
        tick(0.5);
        check(vault_log_has("stash.baseline act=capture why=open ver=1 items=1") && ssState() == "-1|1|0|1",
              "stash-baseline: the first Host open captures the container as the ver 1 baseline");
        G.scConsumer("1|8|1", sc, 0);
        check(vault_log_has("stash.lock act=acquire pid=2"),
              "stash-baseline: a client lock is granted once the Host baseline exists");

        // 2. Backup before the wipe, written first; restore brings the old container back.
        hostStash("S1;1|Medkit", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora"), mkItem(11, 2, "Bandage")};
        bool removeSeen = false, bakAtWipe = false;
        G.onRemove = [&] {
            if (!removeSeen)
            {
                removeSeen = true;
                bakAtWipe = fs::exists(bakFile);
            }
        };
        G.stashOpen = true;
        tick(0.5);
        std::string bakText;
        check(removeSeen && bakAtWipe && raw_read_all(bakFile, bakText) &&
                  bakText.find("S1;1|GunFora;2|Bandage") != std::string::npos &&
                  vault_log_has("stash.backup ok=1 gen=1 kind=host items=2"),
              "stash-backup: the container is written to the backup file before the host wipe");
        check(vault_log_has("wiped_sids=GunFora,Bandage created_sids=Medkit") && hasItem("Medkit") &&
                  !hasItem("GunFora"),
              "stash-apply: the host apply logs the wiped and created SIDs");
        G.stashOpen = false;
        tick(0.5);
        const std::string listing =
            G.cmds.count("stashrestore") ? G.cmds["stashrestore"]({"stashrestore", "list"}) : "";
        check(listing.find("5A5A5A5A#1 ") != std::string::npos &&
                  listing.find("kind=host items=2") != std::string::npos,
              "stash-restore: the backup is listed");
        G.cmds["stashrestore"]({"stashrestore"});
        check(vault_log_has("stash.restore ok=1 gen=1 kind=host"),
              "stash-restore: restoring the newest backup is logged");
        G.stashOpen = true;
        tick(0.5);
        check(hasItem("GunFora") && hasItem("Bandage") && !hasItem("Medkit"),
              "stash-restore: the next Host open puts the backed-up container back");
        G.stashOpen = false;
        tick(0.5);

        // 3. A payload that does not descend from a Host capture never replaces the Host container.
        hostStash("S1;1|Medkit", false);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        check(vault_log_has("stash.apply act=refuse why=no_host_base") && G.createdItems.empty() &&
                  hasItem("GunFora") && vault_log_has("stash.backup ok=1 gen=1 kind=payload") &&
                  ssState() == "0|2|1|1" && stashUiMsgs() == 1,
              "stash-origin: a client-origin payload is refused at host apply, set aside, and the Host baseline wins");
        G.stashOpen = false;
        tick(0.5);
        // An empty Host container has nothing to lose: the payload applies and the lineage anchors there.
        hostStash("S1;1|Medkit", false);
        G.stashOpen = true;
        tick(0.5);
        check(hasItem("Medkit") && vault_log_has("stash.baseline act=adopt why=empty_host") &&
                  !vault_log_has("stash.apply act=refuse"),
              "stash-origin: a client-origin payload still applies onto an empty Host container");
        G.stashOpen = false;
        tick(0.5);

        // A payload that already holds everything the Host container holds (the Host applied it before the flag
        // existed) is not set aside: it applies and becomes the Host lineage.
        hostStash("S1;1|GunFora;1|Medkit", false);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        check(hasItem("Medkit") && hasItem("GunFora") && vault_log_has("stash.baseline act=adopt why=overlap") &&
                  !vault_log_has("stash.apply act=refuse"),
              "stash-origin: an unflagged payload that shares the Host container applies instead of being refused");
        G.stashOpen = false;
        tick(0.5);

        // An older save where the joiner withdrew an item after the Host's last open: the payload applies, the
        // withdrawn item does not come back (no duplication), and the old container is set aside first.
        hostStash("S1;1|GunFora", false);
        G.mockPawnItems = {mkItem(10, 1, "GunFora"), mkItem(11, 1, "Medkit")};
        G.stashOpen = true;
        tick(0.5);
        check(!vault_log_has("stash.apply act=refuse") && hasItem("GunFora") && !hasItem("Medkit") &&
                  G.createdItems.size() == 1 && vault_log_has("stash.backup ok=1 gen=1 kind=host items=2"),
              "stash-origin: an older save's payload with a joiner withdrawal applies without duplicating items");
        G.stashOpen = false;
        tick(0.5);

        // The starting pistol is base kit: a payload record for it is not recreated, a wipe leaves the container's own
        // copy alone, and a capture never carries it.
        hostStash("S1;1|Gun_SkifGun_HG;1|Medkit", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora"), mkItem(12, 1, "Gun_SkifGun_HG")};
        G.stashOpen = true;
        tick(0.5);
        int pistols = 0;
        for (const auto &it : G.mockPawnItems)
            pistols += it.st.sid == "Gun_SkifGun_HG" ? 1 : 0;
        check(
            G.createdItems.size() == 1 && std::get<0>(G.createdItems[0]) == "Medkit" && pistols == 1 &&
                !hasItem("GunFora") && vault_log_has("skip_kit=1") && vault_log_has("kept_kit=1"),
            "stash-kit: a payload record for the starting pistol is skipped and the container's copy survives a wipe");
        G.stashOpen = false;
        tick(0.5);
        hostStash(nullptr, false);
        G.mockPawnItems = {mkItem(10, 1, "Gun_SkifGun_HG"), mkItem(11, 1, "Medkit")};
        G.stashOpen = true;
        tick(0.5);
        G.stashOpen = false;
        tick(0.5);
        check(vault_log_has("stash.baseline act=capture why=open ver=1 items=1"),
              "stash-kit: a captured container leaves the starting pistol out of the shared payload");

        // A host that only lacks records the last load could not create is topped up, not wiped, on every load;
        // a carried record the container already holds is not added twice.
        hostStash("S1;1|Medkit;2|Unknown", true);
        G.failCreateSids = {"Unknown"};
        G.stashOpen = true;
        tick(0.5);
        G.stashOpen = false;
        tick(0.5);
        s2m_vault::host_on_load(sg);
        vault_clear_logs();
        G.stashOpen = true;
        tick(0.5);
        check(vault_log_has("stash.apply ok=1 who=host mode=add") && vault_log_has("wiped=0") &&
                  !vault_log_has("stash.backup") && hasItem("Medkit") && G.mockPawnItems.size() == 1,
              "stash-lossless: a repeated load with an uncreatable record tops up instead of wiping");
        G.mockPawnItems.push_back(mkItem(30, 2, "Unknown"));
        tick(0.5);
        vault_clear_logs();
        G.stashOpen = false;
        tick(0.0);
        bool dedup = false;
        {
            std::lock_guard<std::mutex> lk(G.logMu);
            for (const auto &l : G.logs)
                if (l.find("stash.update ok=1 why=close") != std::string::npos &&
                    l.find("items=2") != std::string::npos)
                    dedup = true;
        }
        check(dedup, "stash-lossless: a carried record the container already holds is not duplicated");
        G.failCreateSids.clear();

        // stashrestore defaults to this save's backups, never another save's newer one.
        {
            const std::string other = "0F0F0F0F0F0F0F0F0F0F0F0F0F0F0F0F";
            hostStash("S1;1|GunFora", true);
            raw_write_atomic(metaDir / ("nola_stash_bak_" + sg + ".txt"), "1000\thost\t1\tS1;1|Mine\n");
            raw_write_atomic(metaDir / ("nola_stash_bak_" + other + ".txt"), "9999999999999\thost\t1\tS1;1|Other\n");
            G.cmds["stashrestore"]({"stashrestore"});
            G.mockPawnItems.clear();
            G.stashOpen = true;
            tick(0.5);
            check(hasItem("Mine") && !hasItem("Other"),
                  "stash-restore: the default backup is the current save's, not a newer one of another save");
            G.stashOpen = false;
            tick(0.5);
            G.cmds["stashrestore"]({"stashrestore", "0F0F0F0F#1"});
            G.stashOpen = true;
            tick(0.5);
            check(hasItem("Other"), "stash-restore: another save's backup needs an explicit selector");
            G.stashOpen = false;
            tick(0.5);
        }

        // A final capture that is nowhere near the last poll is not trusted (the widget's container may be gone).
        hostStash("S1;1|GunFora", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        G.mockPawnItems.clear();
        for (uint32_t i = 0; i < 8; ++i)
            G.mockPawnItems.push_back(mkItem(100 + i, 1, "Junk"));
        G.stashOpen = false;
        tick(0.0);
        check(vault_log_has("stash.update act=skip why=close_skip") && ssState() == "-1|1|0|0",
              "stash-close: a final capture far from the last poll is dropped and the payload is no longer the Host's");
        // Until the Host reopens, a client cannot lock the stash (it could take items the Host already took).
        vault_clear_logs();
        G.scConsumer("1|9|1", sc, 0);
        check(vault_log_has("stash.lock act=deny why=host_close_unread") && !vault_log_has("stash.lock act=acquire"),
              "stash-close: a client claim after an unread Host close is refused");
        G.stashOpen = true;
        tick(0.5);
        G.stashOpen = false;
        tick(0.5);
        check(vault_log_has("stash.update ok=1 why=late_capture") && ssState() == "-1|2|0|1",
              "stash-close: the Host's reopen republishes its container");
        G.scConsumer("1|10|2", sc, 0);
        check(vault_log_has("stash.lock act=acquire pid=2"),
              "stash-close: a client claim is granted again after the Host's reopen");
        G.scConsumer("0", sc, 0);
        tick(0.5);

        // A DLL reload resumes the payload, its version and the applied flag.
        hostStash("S1;1|GunFora", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        G.mockPawnItems.push_back(mkItem(20, 1, "Bandage"));
        tick(0.5);
        G.stashOpen = false;
        tick(0.0); // the Host edited and closed: ver 2
        G.hotBlob.clear();
        if (G.hotCapturer)
            G.hotCapturer(G.hotHandoff);
        s2m_vault::host_on_load("0E0E0E0E0E0E0E0E0E0E0E0E0E0E0E0E"); // a stand-in reload: the state is wiped
        check(ssState() == "-1|0|0|0", "stash-hot: the reset state starts without a baseline");
        G.modInit();
        check(ssState() == "-1|2|0|1" && vault_log_has("stash.hot_restore ok=1 ver=2 items=2 base=1 applied=1"),
              "stash-hot: a reload keeps ver, host base and the applied flag");
        vault_clear_logs();
        G.stashOpen = true;
        tick(0.5);
        check(!vault_log_has("stash.apply") && !vault_log_has("stash.baseline"),
              "stash-hot: the first Host open after a reload neither wipes nor re-baselines");
        G.stashOpen = false;
        tick(0.5);

        // The stash flags in NolaMeta round-trip on their own.
        {
            s2m_vault::meta::EnvEnvelope e;
            e.world.shared_stash = "S1;1|A";
            e.world.stash_host_base = true;
            e.world.stash_ver = 9;
            e.world.stash_applied = true;
            auto bytes = s2m_vault::meta::encode_envelope(e);
            s2m_vault::meta::EnvEnvelope back;
            const bool ok =
                s2m_vault::meta::decode_envelope(std::span<const uint8_t>(bytes.data(), bytes.size()), back);
            e.world.stash_host_base = false;
            e.world.stash_ver = 0;
            e.world.stash_applied = false;
            auto bytes2 = s2m_vault::meta::encode_envelope(e);
            s2m_vault::meta::EnvEnvelope back2;
            const bool ok2 =
                s2m_vault::meta::decode_envelope(std::span<const uint8_t>(bytes2.data(), bytes2.size()), back2);
            check(ok && ok2 && back.world.stash_host_base && back.world.stash_ver == 9 && back.world.stash_applied &&
                      !back2.world.stash_host_base && back2.world.stash_ver == 0 && !back2.world.stash_applied,
                  "stash-meta: the host-base, version and applied TLVs round-trip and default to off");
        }

        // 4. Records the container cannot take survive a client round trip verbatim.
        reset_env(root);
        vault_clear_logs();
        G.flagsI["sharedstash"] = 1;
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = true;
        G.containerLive = true;
        G.mockPawnItems.clear();
        G.createdItems.clear();
        G.rejectSids = {"BadSid"};
        G.failCreateSids = {"Unknown"};
        G.ssConsumer("1|5|1|1", sn);
        G.vaConsumer("SR|5|0/1|S1;1|BadSid;1|Medkit;2|Unknown", sn);
        G.stashOpen = true;
        tick(1.0);
        check(vault_log_has("stash.apply ok=1 who=client") && vault_log_has("fail=1 skip=1 unapplied=2") &&
                  vault_log_has("fail_sids=BadSid,Unknown"),
              "stash-lossless: skipped and failed records are counted and their first SIDs logged");
        G.mockPawnItems.push_back(mkItem(5000, 1, "Bandage"));
        tick(0.5);
        G.stashOpen = false;
        vault_clear_logs();
        tick(0.5);
        const std::string frame = G.vbProducer();
        check(vault_log_u64("stash.upload act=start", "items=") == 4 && frame.rfind("TS|", 0) == 0 &&
                  frame.find("1|BadSid") != std::string::npos && frame.find("2|Unknown") != std::string::npos &&
                  frame.find("1|Medkit") != std::string::npos && frame.find("1|Bandage") != std::string::npos,
              "stash-lossless: a client upload carries the records it could not apply verbatim");
        G.rejectSids.clear();
        G.failCreateSids.clear();
        G.stashOpen = false;

        // 5. Closing the stash takes a final capture: an edit made after the last 0.25 s poll is not lost.
        G.isHost = true;
        G.isClient = false;
        hostStash("S1;1|GunFora", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        check(vault_log_has("stash.apply act=skip why=same"),
              "stash-close: a container equal to the payload is not wiped");
        G.mockPawnItems.push_back(mkItem(20, 1, "Bandage"));
        G.stashOpen = false;
        tick(0.0); // no poll ran since the edit
        check(vault_log_has("stash.update ok=1 why=close ver=2") && ssState() == "-1|2|0|1",
              "stash-close: the close takes a final capture instead of trusting the last poll");
        // A close that cannot be read is logged, and the next open treats the container as the Host's latest state.
        hostStash("S1;1|GunFora", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        G.mockPawnItems.push_back(mkItem(20, 1, "Bandage"));
        G.mockPawnReady = false;
        G.stashOpen = false;
        tick(0.0);
        check(vault_log_has("stash.capture ok=0 who=host why=close") && !vault_log_has("stash.update") &&
                  ssState() == "-1|1|0|0",
              "stash-close: a failed capture is logged, never counted as an unchanged stash, and blocks client locks");
        G.mockPawnReady = true;
        G.stashOpen = true;
        tick(0.5);
        check(vault_log_has("stash.update ok=1 why=late_capture"),
              "stash-close: the next open commits what the unreadable close left behind");
        G.stashOpen = false;
        tick(0.5);

        // 6. The NolaMeta write carries the live container while the stash is open.
        hostStash("S1;1|GunFora", true);
        G.mockPawnItems = {mkItem(10, 1, "GunFora")};
        G.stashOpen = true;
        tick(0.5);
        G.mockPawnItems.push_back(mkItem(20, 1, "Bandage"));
        tick(0.5); // the poll picks the edit up
        s2m_vault::host_on_enqueue_save(sg, nullptr, 0);
        s2m_vault::vault_flush_sync();
        std::string metaBin;
        s2m_vault::meta::EnvEnvelope metaEnv;
        const fs::path metaFile = metaDir / ("nola_" + sg + ".sav");
        for (int ms = 0; ms < 500 && !fs::exists(metaFile); ms += 5)
            Sleep(5);
        check(raw_read_all(metaFile, metaBin) &&
                  s2m_vault::meta::decode_envelope(
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(metaBin.data()), metaBin.size()),
                      metaEnv) &&
                  metaEnv.world.shared_stash == "S1;1|Bandage;1|GunFora" && metaEnv.world.stash_host_base,
              "stash-meta: the NolaMeta write uses the live container while the stash is open");
        G.stashOpen = false;
        tick(0.5);

        G.containerLive = false;
        G.mockPawnItems.clear();
        G.mockPawnReady = false;
        G.flagsI["sharedstash"] = 0;
    }

    // -------------------------------------------------------------------------
    // Wired Vault hydration <-> loadscreen radiation clamp (lsrad) integration
    // -------------------------------------------------------------------------
    {
        reset_env(root);
        G.flagsI["hostinvsave"] = 1;
        G.flagsI["sharedstash"] = 0;
        G.oodleReady = true;
        G.mockRadiation = 0.0f;
        G.forceSetRadCalls = 0;
        G.reanchorCalls = 0;
        lsx::dose_reset(G.mockDose);

        // 1) Host builds a NOLA_CDC1 envelope capturing mock pawn radiation = 42.0 under the active ckey.
        const std::string radCid = "campRad42";
        const std::string radGuid = "CAFEBABE01234567CAFEBABE01234567";
        const fs::path hostSaveRoot = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host";
        G.saveApiDir = (root / "saved").string();
        fs::create_directories(hostSaveRoot / "Data", ec);
        fs::create_directories(hostSaveRoot / "NolaMeta", ec);
        G.modInit();
        raw_write_atomic(hostSaveRoot / "Data" / (radGuid + ".sav"), "SAVEDATA");
        raw_write_atomic(root / "bridge" / "quest_log.txt", "1.0\tev_0\r\n");
        s2m_vault::host_set_timeline(radCid, 1, false);
        G.mockPawnReady = true;
        G.mockRadiation = 42.0f;
        std::vector<uint8_t> rawWorld(64 * 1024, 0x33);
        s2m_vault::host_on_enqueue_save(radGuid, rawWorld.data(), rawWorld.size());
        G.mockPawnReady = false;
        G.mockRadiation = 0.0f;
        std::string pkg;
        bool built = false;
        for (int ms = 0; ms < 500; ms += 5)
        {
            if (G.sxBuilder && G.sxBuilder("w", "", pkg))
            {
                built = true;
                break;
            }
            if (pkg != "WAIT")
                break;
            Sleep(5);
        }
        check(built && pkg.rfind("NOLA_CDC1", 0) == 0, "vault-lsrad: host builds envelope carrying ep.radiation=42");

        // 2) Switch to Client: receive CDC world + arm hydration while loading screen is held.
        G.isHost = false;
        G.isClient = true;
        G.mockPawnReady = false;
        if (G.roleCb)
            G.roleCb("host", "client");
        G.reanchorCalls = 0;
        std::string hg, cidOut, apOut, rwOut, errOut;
        int hsOut = 0, khOut = 0;
        bool hasPosOut = false;
        double hposOut[3] = {};
        const bool took =
            s2m_vault::client_take_raw_world(pkg, hg, cidOut, hsOut, khOut, apOut, hasPosOut, hposOut, rwOut, errOut);
        check(took && hg == radGuid, "vault-lsrad: client decodes envelope into prefetch cache");

        s2m_vault::client_on_host_save_loaded(radGuid, 0, 1);
        check(s2m_vault::client_hydration_busy(), "vault-lsrad: hydrationBusy armed on host save load");

        // Loadscreen ticks while hydrating: clamping must stay suspended and never latch 0 or wipe 42 -> 0.
        G.mockRadiation = 0.0f;
        lsx::DoseOut d0 =
            lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, G.mockRadiation);
        check(d0.suspended && !d0.clamp && !G.mockDose.on,
              "vault-lsrad: suspends clamping while client_hydration_busy() is true");
        G.nowS += 0.2;
        lsx::DoseOut dMid =
            lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, 42.0f);
        check(dMid.suspended && !dMid.clamp && !G.mockDose.on,
              "vault-lsrad: does not clamp radiation rise to 0 during active hydration");

        // Pawn spawns -> real s2m_vault applies ForceSetRadiation(42.0), calls reanchor, finishes restore.
        G.mockPawnReady = true;
        G.nowS += 0.2;
        G.vaultTick();
        check(G.forceSetRadCalls >= 1 && G.mockRadiation == 42.0f && !s2m_vault::client_hydration_busy() &&
                  G.reanchorCalls >= 2,
              "vault-lsrad: vault restores rad=42, clears hydrationBusy, and invokes reanchor callback");

        // Next loadscreen tick sees hydrating true->false, latches 42.0, then clamps 48.5 -> 42.0 and follows decay.
        G.nowS += 0.1;
        lsx::DoseOut dLatch =
            lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, G.mockRadiation);
        check(dLatch.reanchored && !dLatch.clamp && G.mockDose.on && G.mockDose.base == 42.0f,
              "vault-lsrad: post-hydration transition latches vault-restored radiation=42");
        G.nowS += 0.1;
        lsx::DoseOut dSpike =
            lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, 48.5f);
        check(dSpike.clamp && dSpike.target == 42.0f,
              "vault-lsrad: clamps subsequent spike 48.5 back to restored baseline 42.0");
        G.nowS += 0.1;
        lsx::DoseOut dDecay =
            lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, 35.0f);
        check(!dDecay.clamp && G.mockDose.base == 35.0f, "vault-lsrad: follows natural radiation decay downward");

        // 3) Abort / timeout path (pawn_timeout) clears hydrationBusy and re-anchors dose.
        G.mockPawnReady = false;
        G.reanchorCalls = 0;
        s2m_vault::client_on_host_save_loaded("11111111111111111111111111111111", 0, 2);
        check(s2m_vault::client_hydration_busy(), "vault-lsrad: abort test arms hydrationBusy");
        (void)lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, 5.0f);
        G.nowS += 95.0;
        G.vaultTick();
        check(!s2m_vault::client_hydration_busy() && G.reanchorCalls >= 1,
              "vault-lsrad: pawn_timeout clears hydrationBusy and re-anchors dose");
        G.nowS += 0.1;
        lsx::DoseOut dAfterAbort =
            lsx::dose_step(G.mockDose, G.nowS, true, true, s2m_vault::client_hydration_busy(), true, 12.0f);
        check(dAfterAbort.reanchored && G.mockDose.on && G.mockDose.base == 12.0f,
              "vault-lsrad: resumes clamping cleanly after hydration abort");

        // 4) Mid-hydration hostinvsave 1 -> 0 -> 1 toggle must clear C.hydrationBusy (never stick on re-enable).
        G.reanchorCalls = 0;
        s2m_vault::client_on_host_save_loaded("22222222222222222222222222222222", 0, 3);
        check(s2m_vault::client_hydration_busy(), "vault-lsrad: hostinvsave toggle arms hydrationBusy");
        G.flagsI["hostinvsave"] = 0;
        G.nowS += 0.2;
        G.vaultTick();
        check(!s2m_vault::client_hydration_busy() && G.reanchorCalls >= 1,
              "vault-lsrad: hostinvsave 1->0 clears hydration and re-anchors dose");
        G.flagsI["hostinvsave"] = 1;
        check(!s2m_vault::client_hydration_busy(),
              "vault-lsrad: re-enabling hostinvsave 0->1 does not resurrect stale hydrationBusy");

        // 5) Role change mid-hydration clears hydrationBusy and re-anchors dose.
        G.reanchorCalls = 0;
        s2m_vault::client_on_host_save_loaded("33333333333333333333333333333333", 0, 4);
        check(s2m_vault::client_hydration_busy(), "vault-lsrad: role-change test arms hydrationBusy");
        if (G.roleCb)
            G.roleCb("client", "solo");
        check(!s2m_vault::client_hydration_busy() && G.reanchorCalls >= 1,
              "vault-lsrad: role change clears hydrationBusy and re-anchors dose");

        // 6) Bounded hydration safety ceiling prevents permanent clamping suspension if hydrating sticks.
        lsx::DoseGuard cg;
        lsx::DoseOut c0 = lsx::dose_step(cg, 100.0, true, true, true, true, 15.0f, 25.0);
        lsx::DoseOut c1 = lsx::dose_step(cg, 124.9, true, true, true, true, 15.0f, 25.0);
        lsx::DoseOut c2 = lsx::dose_step(cg, 125.0, true, true, true, true, 15.0f, 25.0);
        lsx::DoseOut c3 = lsx::dose_step(cg, 125.1, true, true, true, true, 22.0f, 25.0);
        check(c0.suspended && c1.suspended && c2.ceilingHit && !c2.clamp && cg.on && cg.base == 15.0f && c3.clamp &&
                  c3.target == 15.0f,
              "vault-lsrad: safety ceiling at 25s re-anchors and resumes clamping");
    }

    // -------------------------------------------------------------------------
    // Save-enqueue hook entry, NolaMeta persistence (enqueue, post-write stamp, save-time rewrite) and the
    // load-side stale-envelope guard for reused slot GUIDs
    // -------------------------------------------------------------------------
    {
        namespace mt = s2m_vault::meta;
        // Pure rules.
        {
            check(mt::write_superseded(2, 0, 1, 5) && !mt::write_superseded(2, 3, 2, 4) &&
                      mt::write_superseded(2, 4, 2, 4) && mt::write_superseded(2, 4, 2, 3) &&
                      !mt::write_superseded(2, 9, 3, 10),
                  "meta-order: an older enqueue or a version not above the committed one is superseded; a newer "
                  "enqueue never is");
            check(mt::write_newer(2, 1, 1, 9) && !mt::write_newer(1, 9, 2, 1) && mt::write_newer(2, 3, 2, 2),
                  "meta-order: enqueue sequence dominates, version orders writes of one enqueue");
            check(mt::sav_mtime_in_window(1000000, 1000000 - mt::kStampSlackMs) &&
                      !mt::sav_mtime_in_window(1000000, 1000000 - mt::kStampSlackMs - 1) &&
                      mt::sav_mtime_in_window(1000000, 1000000 + mt::kStampWriteWindowMs) &&
                      !mt::sav_mtime_in_window(1000000, 1000000 + mt::kStampWriteWindowMs + 1),
                  "meta-window: the enqueue window is [enqueue - slack, enqueue + W]");
            int hashCalls = 0;
            auto hashOf = [&](uint64_t v) {
                return [&hashCalls, v]() -> std::optional<uint64_t> {
                    ++hashCalls;
                    return v;
                };
            };
            mt::EnvHeader h;
            h.unix_ms = 5000000;
            h.sav_size = 10;
            h.sav_mtime_ms = 4000000;
            h.sav_hash = 77;
            mt::SavFileId sf;
            sf.present = true;
            sf.size = 11;
            sf.mtime_ms = 4000000;
            check(mt::judge_meta(h, sf, 0, hashOf(77)) == mt::MetaVerdict::Stale && hashCalls == 0,
                  "meta-judge: a stamped size mismatch is stale without reading the file");
            sf.size = 10;
            check(mt::judge_meta(h, sf, 0, hashOf(1)) == mt::MetaVerdict::StampMatch && hashCalls == 0,
                  "meta-judge: equal size and write time match without hashing");
            sf.mtime_ms = 4100000;
            check(mt::judge_meta(h, sf, 0, hashOf(77)) == mt::MetaVerdict::StampMatch && hashCalls == 1,
                  "meta-judge: a copied .sav (new mtime, same bytes) still matches by hash");
            check(mt::judge_meta(h, sf, 0, hashOf(78)) == mt::MetaVerdict::Stale,
                  "meta-judge: same size, different bytes is stale");
            check(mt::judge_meta(h, sf, 0, [] { return std::optional<uint64_t>(); }) == mt::MetaVerdict::Unproven,
                  "meta-judge: an unreadable .sav proves nothing");
            sf.present = false;
            check(mt::judge_meta(h, sf, 0, hashOf(0)) == mt::MetaVerdict::Unproven,
                  "meta-judge: no .sav proves nothing");
            mt::EnvHeader u;
            u.enq_seq = 1;
            u.unix_ms = 9000000;
            sf.present = true;
            sf.mtime_ms = 9000500;
            check(mt::judge_meta(u, sf, 0, hashOf(0)) == mt::MetaVerdict::WindowOk,
                  "meta-judge: an unstamped envelope accepts a .sav written right after its enqueue");
            sf.mtime_ms = 9000000 + mt::kStampWriteWindowMs + 1000;
            check(mt::judge_meta(u, sf, 0, hashOf(0)) == mt::MetaVerdict::Stale,
                  "meta-judge: an unstamped envelope rejects a .sav written long after its enqueue");
            sf.mtime_ms = 9000000 - mt::kStampSlackMs - 1000;
            check(mt::judge_meta(u, sf, 0, hashOf(0)) == mt::MetaVerdict::Stale,
                  "meta-judge: an unstamped envelope rejects a .sav older than its enqueue");
            u.unix_ms = 0;
            check(mt::judge_meta(u, sf, 0, hashOf(0)) == mt::MetaVerdict::Unproven,
                  "meta-judge: an enqueue-written envelope without a time proves nothing");
            mt::EnvHeader lg;
            lg.unix_ms = 1796805744000ULL; // constant written by older builds, never compared
            sf.mtime_ms = 5000000;
            check(mt::judge_meta(lg, sf, 5000000 + mt::kLegacySlackMs, hashOf(0)) == mt::MetaVerdict::LegacyOk &&
                      mt::judge_meta(lg, sf, 6000000, hashOf(0)) == mt::MetaVerdict::LegacyOk &&
                      mt::judge_meta(lg, sf, 5000000 - mt::kLegacySlackMs, hashOf(0)) == mt::MetaVerdict::LegacyOk &&
                      mt::judge_meta(lg, sf, 5000000 - mt::kLegacySlackMs - 1, hashOf(0)) == mt::MetaVerdict::Stale,
                  "meta-judge: a legacy envelope is kept while the .sav is not newer than the meta file (+slack)");
            check(mt::judge_meta(lg, sf, 0, hashOf(0)) == mt::MetaVerdict::Unproven,
                  "meta-judge: a legacy envelope without a meta file time proves nothing");

            // Stamp fields round-trip; an envelope without them still decodes (backward compatibility).
            mt::EnvEnvelope e;
            e.header.hguid = "G";
            e.header.unix_ms = 123456;
            e.header.enq_seq = 7;
            e.header.sav_size = 4096;
            e.header.sav_mtime_ms = 99;
            e.header.sav_hash = 0xDEADBEEFULL;
            auto stampedBytes = mt::encode_envelope(e);
            mt::EnvEnvelope d;
            check(mt::decode_envelope(stampedBytes, d) && d.header.stamped() && d.header.enq_seq == 7 &&
                      d.header.sav_size == 4096 && d.header.sav_mtime_ms == 99 && d.header.sav_hash == 0xDEADBEEFULL &&
                      d.header.unix_ms == 123456,
                  "meta-tlv: enqueue sequence and save stamp round-trip");
            mt::EnvEnvelope plain;
            plain.header.hguid = "G";
            plain.header.unix_ms = 123456;
            auto plainBytes = mt::encode_envelope(plain);
            check(mt::decode_envelope(plainBytes, d) && !d.header.stamped() && d.header.enq_seq == 0 &&
                      plainBytes.size() < stampedBytes.size(),
                  "meta-tlv: an envelope without identity tags decodes as unstamped");
            mt::EnvPlayer vp;
            vp.x = 5.0;
            vp.money = 1;
            vp.pack.push_back({9, "OldSid"});
            vp.player_mod_blobs = ";M|/Game/Old.Old_C|bin|AAAA";
            check(mt::apply_v1_loadout("V1|-7|55;W|3|WornSid|2;W|99|BadSlot;I|0|ZeroSid;I|4|PackSid;T|camp|9;"
                                       "M|/Game/New.New_C|bin|BBBB",
                                       vp) &&
                      vp.money == -7 && vp.hp == 55.0f && vp.x == 5.0 && vp.worn.size() == 1 && vp.worn[0].slot == 3 &&
                      vp.worn[0].stack_count == 2 && vp.worn[0].enc_sid == "WornSid" && vp.pack.size() == 1 &&
                      vp.pack[0].count == 4 && vp.pack[0].enc_sid == "PackSid" &&
                      vp.player_mod_blobs == ";M|/Game/Old.Old_C|bin|AAAA",
                  "meta-v1: a loadout text replaces money/worn/pack, keeps other fields and an existing mod blob");
            mt::EnvPlayer vq;
            check(mt::apply_v1_loadout("V1|5|100;M|/Game/New.New_C|bin|BBBB", vq) &&
                      vq.player_mod_blobs == ";M|/Game/New.New_C|bin|BBBB" && !mt::apply_v1_loadout("X1|5", vq),
                  "meta-v1: mod records seed an empty blob; a non-V1 text is refused");
            auto overridden = mt::encode_envelope_with_header(plain, e.header);
            check(mt::decode_envelope(overridden, d) && d.header.stamped() && d.header.enq_seq == 7,
                  "meta-tlv: a header override stamps an envelope without copying its body");
        }

        // A thread-pool work object runs one callback per submit, so the gate must hand out a submit only when the
        // worker is idle, and the worker must release it in the same step that finds its queue empty.
        {
            struct FakePool
            {
                std::mutex mu;
                mt::WorkGate gate;
                std::vector<int> queue;
                int submits = 0;
                int pending = 0; // callbacks submitted but not yet run
                void enqueue(int v)
                {
                    std::lock_guard<std::mutex> lk(mu);
                    queue.push_back(v);
                    if (gate.request())
                    {
                        ++submits;
                        ++pending;
                    }
                }
                // One pool callback: drain until empty; `between` runs after the first batch was taken.
                std::vector<int> runCallback(const std::function<void()> &between = nullptr)
                {
                    std::vector<int> done;
                    --pending;
                    bool first = true;
                    for (;;)
                    {
                        std::vector<int> batch;
                        {
                            std::lock_guard<std::mutex> lk(mu);
                            if (queue.empty())
                            {
                                gate.idle();
                                break;
                            }
                            batch.swap(queue);
                        }
                        if (first && between)
                            between();
                        first = false;
                        done.insert(done.end(), batch.begin(), batch.end());
                    }
                    return done;
                }
            } pool;
            pool.enqueue(1);
            pool.enqueue(2);
            check(pool.submits == 1, "work-gate: two requests while idle submit one callback");
            auto first = pool.runCallback([&] { pool.enqueue(3); });
            check(first == std::vector<int>({1, 2, 3}) && pool.submits == 1 && pool.pending == 0,
                  "work-gate: a request made while the worker runs is drained by that worker, not by a new callback");
            pool.enqueue(4);
            check(pool.submits == 2 && pool.pending == 1,
                  "work-gate: once the worker has gone idle the next request submits again");
            (void)pool.runCallback();
            pool.gate.request();
            pool.gate.reset();
            check(pool.gate.request(), "work-gate: reset lets a restarted pool submit again");
        }

        reset_env(root / "metaslots");
        const fs::path rn = root / "metaslots";
        G.saveApiDir = (rn / "saved").string();
        const fs::path hostRoot = rn / "saved" / "STEAM" / "SaveGamesNOLA" / "Host";
        const fs::path metaDir = hostRoot / "NolaMeta";
        const fs::path dataDir = hostRoot / "Data";
        const fs::path bridge = rn / "bridge";
        fs::create_directories(metaDir, ec);
        fs::create_directories(dataDir, ec);
        G.flagsI["hostinvsave"] = 1;

        const std::string ckey = "metaCliKey";
        const std::string gLoad = "A0A0A0A0A0A0A0A0A0A0A0A0A0A0A0A0";
        constexpr uint64_t kFtEpoch = 116444736000000000ULL;
        auto nowMs = [] { return static_cast<uint64_t>(s2m_vault::host_now_unix_sec() * 1000.0); };
        auto mtimeOf = [&](const fs::path &p) -> uint64_t {
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fad))
                return 0;
            const uint64_t ft =
                (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
            return (ft - kFtEpoch) / 10000ULL;
        };
        auto setMtime = [&](const fs::path &p, uint64_t unixMs) {
            HANDLE h =
                CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return false;
            const uint64_t ft = unixMs * 10000ULL + kFtEpoch;
            const FILETIME f{static_cast<DWORD>(ft & 0xFFFFFFFFULL), static_cast<DWORD>(ft >> 32)};
            const BOOL ok = SetFileTime(h, nullptr, nullptr, &f);
            CloseHandle(h);
            return ok != 0;
        };
        auto clearLogs = [&] { vault_clear_logs(); };
        auto sawLog = [&](const std::string &needle) { return vault_log_has(needle); };
        auto flush = [] { s2m_vault::vault_flush_sync(); };
        auto metaPathOf = [&](const std::string &g) { return metaDir / ("nola_" + g + ".sav"); };
        auto readMeta = [&](const std::string &g, mt::EnvEnvelope &env) {
            std::string bin;
            return raw_read_all(metaPathOf(g), bin) &&
                   mt::decode_envelope(
                       std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(bin.data()), bin.size()), env);
        };
        auto putSav = [&](const std::string &g, std::string_view bytes) {
            raw_write_atomic(dataDir / (g + ".sav"), bytes);
        };
        // The ledger mirror worker may still be reading taken.txt after a load (which would fail the atomic replace).
        auto writeTaken = [&](const char *v) {
            s2m_vault::vault_flush_sync();
            raw_write_atomic(bridge / "taken.txt", std::string(v) + "\r\n");
        };
        auto takenNow = [&] {
            std::string t;
            raw_read_all(bridge / "taken.txt", t);
            return t;
        };
        uint64_t seqCtr = 100;
        auto pushInv = [&](int64_t money) {
            mt::EnvPlayer ep;
            ep.ckey = ckey;
            ep.money = money;
            std::vector<uint8_t> bin = mt::encode_player_blob(ep);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            x0::Snap sn;
            G.vsConsumer("I|" + std::to_string(++seqCtr) + "|campN|" + ckey + "|0/1|" + b64, sn, 0);
        };
        // The host is on a settled timeline and the peer is unfenced: its #VS lands in H.shadow.
        auto freshTimeline = [&] {
            s2m_vault::host_on_load(gLoad);
            s2m_vault::host_set_timeline("campN", 10, false);
            send_vb("P|" + std::to_string(++seqCtr) + "|" + gLoad + "|" + ckey);
        };
        auto enqueueFresh = [&](const std::string &g, int64_t money) {
            freshTimeline();
            pushInv(money);
            writeTaken("loot_SAVE");
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            flush();
        };
        auto loadChecked = [&](const std::string &g) {
            writeTaken("loot_LIVE");
            clearLogs();
            s2m_vault::host_on_load(g);
        };
        auto accepted = [&] {
            return sawLog("vault.meta_load ok=1") && !sawLog("vault.meta_stale") && !sawLog("shadow_clear");
        };
        auto rejected = [&](const std::string &g, const char *why) {
            return sawLog("vault.meta_stale save=" + g.substr(0, 8) + " why=" + why) &&
                   sawLog("vault.timeline act=shadow_clear why=no_nola_meta") && !sawLog("vault.meta_load ok=1") &&
                   takenNow().find("loot_LIVE") != std::string::npos &&
                   takenNow().find("loot_SAVE") == std::string::npos;
        };

        // 1. The hook's third argument is a delegate (pointer + DelegateSize), never save bytes.
        {
            struct FakeDelegate
            {
                void *data;
                int32_t size;
            } dg{reinterpret_cast<void *>(0x1000), 4};
            uint8_t desc[0x20] = {};
            const uint32_t gw[4] = {0xCAFE0001u, 0xCAFE0002u, 0xCAFE0003u, 0xCAFE0004u};
            std::memcpy(desc + 4, gw, sizeof gw);
            const std::string gSlm = "CAFE0001CAFE0002CAFE0003CAFE0004";
            auto readGuid = [](const uint8_t *d, char out[33]) {
                uint32_t g[4] = {};
                std::memcpy(g, d + 4, sizeof g);
                std::snprintf(out, 33, "%08X%08X%08X%08X", g[0], g[1], g[2], g[3]);
                return true;
            };
            auto readFail = [](const uint8_t *, char[33]) { return false; };

            freshTimeline();
            clearLogs();
            const uint64_t before = nowMs();
            s2m_vault::host_on_slm_enqueue(desc, &dg, false, true, readGuid);
            flush();
            mt::EnvEnvelope se;
            check(sawLog("vault.enqueue_save save=CAFE0001 ") && sawLog("raw_b=0") && sawLog(" ms=") &&
                      readMeta(gSlm, se) && se.header.hguid == gSlm && se.header.enq_seq != 0 && !se.header.stamped() &&
                      se.header.unix_ms >= before && se.header.unix_ms <= nowMs(),
                  "save-hook: the enqueue entry writes the envelope from host state (no save bytes, raw_b=0) with "
                  "the enqueue time, whatever the delegate argument holds");

            clearLogs();
            s2m_vault::host_on_slm_enqueue(desc, &dg, false, false, readGuid);
            G.isHost = false;
            s2m_vault::host_on_slm_enqueue(desc, &dg, false, true, readGuid);
            G.isHost = true;
            s2m_vault::host_on_slm_enqueue(nullptr, &dg, false, true, readGuid);
            s2m_vault::host_on_slm_enqueue(desc, &dg, false, true, readFail);
            check(sawLog("vault.enqueue_skip why=not_game_thread") && sawLog("vault.enqueue_skip why=not_host") &&
                      sawLog("vault.enqueue_skip why=no_descriptor") && sawLog("vault.enqueue_skip why=guid_read_fail"),
                  "save-hook: every refusal (not GT, not host, no descriptor, GUID read fail) is logged");
            check(vault_log_count("vault.enqueue_save") == 0, "save-hook: no refused call produced an envelope");
            clearLogs();
            s2m_vault::host_on_slm_enqueue(desc, &dg, true, true, readGuid);
            check(vault_log_count("vault.enqueue_") == 0, "save-hook: after shutdown the hook stays silent");
        }

        // 2. host_on_enqueue_save(guid, nullptr, 0) persists the client shadow + world; the load restores it.
        {
            const std::string g = "5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A";
            enqueueFresh(g, 500);
            mt::EnvEnvelope e;
            check(readMeta(g, e) && e.players.count(ckey) && e.players[ckey].money == 500 &&
                      e.world.loot_taken.find("loot_SAVE") != std::string::npos && e.header.hguid == g,
                  "meta-persist: the enqueue writes nola_<hguid>.sav with the client shadow and world ledgers");
            loadChecked(g);
            int64_t money = 0;
            int fk = 0, lk = 0;
            check(accepted() && s2m_vault::host_env_player_snapshot(g, ckey, money, fk, lk) && money == 500 &&
                      takenNow().find("loot_SAVE") != std::string::npos,
                  "meta-persist: loading that GUID restores the shadow without shadow_clear");
        }

        // 2b. The record a client uploaded for a save survives a load of exactly that save when no usable
        // .nola_meta exists; a later write of the same slot forgets it.
        {
            const std::string g = "5D5D5D5D5D5D5D5D5D5D5D5D5D5D5D5D";
            const std::string gear = "V1|700|100;I|2|KeepSid";
            freshTimeline();
            putSav(g, "SAV_D_CONTENT");
            s2m_vault::host_on_save(g);
            send_vb("S|51|" + g + "|" + ckey + "|0/1|" + gear);
            send_vb("S|52|latest|" + ckey + "|0/1|V1|1|100;I|1|LaterSid"); // newer than the save
            check(!fs::exists(metaPathOf(g)), "no-meta-keep: setup has no envelope for the save");
            loadChecked(g);
            std::string out, src;
            check(sawLog("vault.timeline act=shadow_restore why=saved_this_session save=5D5D5D5D players=1") &&
                      !sawLog("vault.meta_load ok=1") && s2m_vault::host_load_payload(g, ckey, out, src) &&
                      out == gear && src == "exact",
                  "no-meta-keep: loading the just-saved GUID without a .nola_meta serves the record stored at save");

            Sleep(20);
            putSav(g, "SAV_D_REWRITTEN");
            s2m_vault::host_on_save(g); // the slot was overwritten and no client has answered for it yet
            loadChecked(g);
            check(!sawLog("act=shadow_restore") && sawLog("vault.timeline act=shadow_clear why=no_nola_meta") &&
                      !s2m_vault::host_load_payload(g, ckey, out, src),
                  "no-meta-keep: an overwritten slot never restores the older version's record");
        }

        // 3. Stamp after the .sav lands + #VS rewrite keeps the original identity.
        {
            const std::string g = "5B5B5B5B5B5B5B5B5B5B5B5B5B5B5B5B";
            enqueueFresh(g, 600);
            mt::EnvEnvelope e1;
            check(readMeta(g, e1) && !e1.header.stamped(), "meta-stamp: the enqueue-time envelope carries no stamp");
            Sleep(40);
            const std::string savBytes = "SAV_B_CONTENT_0123456789";
            putSav(g, savBytes);
            clearLogs();
            s2m_vault::host_on_save(g);
            flush();
            mt::EnvEnvelope e2;
            check(sawLog("vault.meta_stamp ok=1") && readMeta(g, e2) && e2.header.stamped() &&
                      e2.header.sav_size == savBytes.size() &&
                      e2.header.sav_hash == nola::hash::xxh64(savBytes.data(), savBytes.size()) &&
                      e2.header.sav_mtime_ms == mtimeOf(dataDir / (g + ".sav")) &&
                      e2.header.unix_ms == e1.header.unix_ms && e2.header.enq_seq == e1.header.enq_seq &&
                      e2.players.count(ckey) && e2.players[ckey].money == 600,
                  "meta-stamp: host_on_save stamps size/mtime/hash once the .sav landed, keeping enqueue identity");

            // The save-time reply arrives after the enqueue and the stamp.
            const std::string gear = "V1|900|80;W|2|ArmorSid|1;I|3|MedkitSid";
            clearLogs();
            send_vb("S|31|" + g + "|" + ckey + "|0/1|" + gear);
            flush();
            mt::EnvEnvelope e3;
            check(readMeta(g, e3) && e3.players.count(ckey) && e3.players[ckey].money == 900 &&
                      e3.players[ckey].hp == 80.0f && e3.players[ckey].worn.size() == 1 &&
                      e3.players[ckey].worn[0].slot == 2 && e3.players[ckey].worn[0].enc_sid == "ArmorSid" &&
                      e3.players[ckey].pack.size() == 1 && e3.players[ckey].pack[0].count == 3 &&
                      e3.players[ckey].pack[0].enc_sid == "MedkitSid",
                  "meta-rewrite: the save-time reply refreshes the structured fields a restore reads");
            {
                std::vector<std::string> wornSids;
                const bool known = s2m_vault::host_peer_worn_sids(0, wornSids);
                const bool gotArmor = wornSids == std::vector<std::string>{"ArmorSid"};
                const bool unknown = !s2m_vault::host_peer_worn_sids(5, wornSids) && wornSids.empty();
                check(known && gotArmor && unknown,
                      "peer-worn: the Host's record of a view yields its worn SIDs; an unknown view yields none");
            }
            check(sawLog("vault.meta_rewrite save=5B5B5B5B") && readMeta(g, e3) && e3.players.count(ckey) &&
                      e3.players[ckey].legacy_v1_payload == gear && e3.header.unix_ms == e1.header.unix_ms &&
                      e3.header.enq_seq == e1.header.enq_seq && e3.header.stamped() &&
                      e3.header.sav_hash == e2.header.sav_hash && e3.header.sav_mtime_ms == e2.header.sav_mtime_ms &&
                      e3.header.sav_size == e2.header.sav_size,
                  "meta-rewrite: the #VS reply rewrites the envelope, keeping enqueue time, sequence and .sav stamp");
            // A periodic upload (named "latest") must neither rewrite the envelope nor touch the structured fields.
            clearLogs();
            send_vb("S|33|latest|" + ckey + "|0/1|V1|111|100;I|1|PeriodicSid");
            flush();
            mt::EnvEnvelope e5;
            int64_t liveMoney = 0;
            int fk = 0, lk = 0;
            check(!sawLog("vault.meta_rewrite") && readMeta(g, e5) && e5.players[ckey].money == 900 &&
                      e5.players[ckey].legacy_v1_payload == gear &&
                      s2m_vault::host_env_player_snapshot(g, ckey, liveMoney, fk, lk) && liveMoney == 900,
                  "meta-rewrite: a periodic upload does not rewrite the envelope or overwrite the structured fields");
            loadChecked(g);
            check(accepted(), "meta-rewrite: the rewritten, stamped envelope still passes the stale-meta check");

            // A reply that arrives after a host load must not rewrite the envelope of the save that was left.
            send_vb("P|" + std::to_string(++seqCtr) + "|" + g + "|" + ckey);
            clearLogs();
            send_vb("S|34|" + g + "|" + ckey + "|0/1|V1|1|100;I|1|LateSid");
            flush();
            mt::EnvEnvelope e6;
            check(!sawLog("vault.meta_rewrite") && readMeta(g, e6) && e6.players[ckey].money == 900,
                  "meta-rewrite: a reply after a host load never rewrites the loaded save's envelope");

            // A reply racing ahead of the stamp: the rewrite queued first must still carry the stamp.
            const std::string g2 = "5C5C5C5C5C5C5C5C5C5C5C5C5C5C5C5C";
            enqueueFresh(g2, 10);
            Sleep(20);
            putSav(g2, "SAV_C_CONTENT");
            s2m_vault::host_on_save(g2);
            send_vb("S|32|" + g2 + "|" + ckey + "|0/1|" + gear); // rewrite queued behind the stamp job
            flush();
            mt::EnvEnvelope e4;
            check(readMeta(g2, e4) && e4.header.stamped() && e4.players[ckey].legacy_v1_payload == gear,
                  "meta-rewrite: stamp and rewrite landing in either order leave a stamped, refreshed envelope");
        }

        // 3b. A load right after the save must read that save's envelope, whether it is still queued or already
        // taken by the worker (held here), without waiting for a flush.
        {
            const std::string gq = "5E5E5E5E5E5E5E5E5E5E5E5E5E5E5E5E";
            freshTimeline();
            pushInv(321);
            writeTaken("loot_SAVE");
            s2m_vault::host_on_enqueue_save(gq, nullptr, 0);
            loadChecked(gq);
            int64_t money = 0;
            int fk = 0, lk = 0;
            check(accepted() && s2m_vault::host_env_player_snapshot(gq, ckey, money, fk, lk) && money == 321,
                  "meta-load: a load straight after the enqueue reads the queued envelope");
            flush();

            const std::string gf = "5F5F5F5F5F5F5F5F5F5F5F5F5F5F5F5F";
            freshTimeline();
            pushInv(654);
            writeTaken("loot_SAVE");
            s2m_vault::vault_test_pause_cdc_worker(true);
            s2m_vault::host_on_enqueue_save(gf, nullptr, 0);
            Sleep(200); // the worker has taken the batch and is holding it
            const bool onDiskBefore = fs::exists(metaPathOf(gf));
            // (no flush here: it would wait for the held worker)
            raw_write_atomic(bridge / "taken.txt", "loot_LIVE\r\n");
            clearLogs();
            s2m_vault::host_on_load(gf);
            money = 0;
            const bool restored = accepted() && s2m_vault::host_env_player_snapshot(gf, ckey, money, fk, lk) &&
                                  money == 654 && takenNow().find("loot_SAVE") != std::string::npos;
            s2m_vault::vault_test_pause_cdc_worker(false);
            flush();
            mt::EnvEnvelope ef;
            check(!onDiskBefore && restored && readMeta(gf, ef) && ef.players[ckey].money == 654,
                  "meta-load: a load while the worker holds the enqueue's write commits the newest envelope itself");
        }

        // 3c. One worker callback at a time: a second enqueue while the first is held starts no second callback,
        // and the held worker still picks it up once released.
        {
            const std::string gw1 = "6A6A6A6A6A6A6A6A6A6A6A6A6A6A6A6A";
            const std::string gw2 = "6B6B6B6B6B6B6B6B6B6B6B6B6B6B6B6B";
            freshTimeline();
            pushInv(11);
            writeTaken("loot_SAVE");
            const int baseCallbacks = s2m_vault::vault_test_cdc_worker_callbacks();
            auto wait_until = [](const std::function<bool()> &done) {
                for (int ms = 0; ms < 10000 && !done(); ms += 5)
                    Sleep(5);
                return done();
            };
            s2m_vault::vault_test_pause_cdc_worker(true);
            s2m_vault::host_on_enqueue_save(gw1, nullptr, 0);
            // The worker callback has started and holds the first batch (it is the one callback counted).
            const bool started =
                wait_until([&] { return s2m_vault::vault_test_cdc_worker_callbacks() > baseCallbacks; });
            // Starting the workers again (module init does) must not clear the gate a live callback still owns.
            s2m_vault::vault_test_restart_workers();
            s2m_vault::host_on_enqueue_save(gw2, nullptr, 0); // submits a second callback unless the first is live
            s2m_vault::vault_test_pause_cdc_worker(false);
            const bool landed = wait_until([&] { return fs::exists(metaPathOf(gw1)) && fs::exists(metaPathOf(gw2)); });
            flush(); // waits for every submitted callback, so the count below is final
            const int callbacks = s2m_vault::vault_test_cdc_worker_callbacks() - baseCallbacks;
            check(started && landed && callbacks == 1,
                  "meta-worker: two enqueues run on one worker callback, and the second still lands without a flush");
            flush();
        }

        // 3c2. The bridge-ledger mirror worker follows the same rule: one callback at a time, also across a worker
        // restart while the first is held, and the second ledger still lands once it is released.
        {
            raw_write_atomic(bridge / "taken.txt", "loot_M1\r\n");
            raw_write_atomic(bridge / "art_taken.txt", "art_M1\r\n");
            std::error_code mec;
            fs::remove(metaDir / "taken.sav", mec);
            fs::remove(metaDir / "art_taken.sav", mec);
            const int baseCallbacks = s2m_vault::vault_test_cloud_worker_callbacks();
            auto wait_until = [](const std::function<bool()> &done) {
                for (int ms = 0; ms < 10000 && !done(); ms += 5)
                    Sleep(5);
                return done();
            };
            s2m_vault::vault_test_pause_cloud_worker(true);
            s2m_vault::cloud_mirror_file_async(L"taken.txt");
            const bool started =
                wait_until([&] { return s2m_vault::vault_test_cloud_worker_callbacks() > baseCallbacks; });
            s2m_vault::vault_test_restart_workers();
            s2m_vault::cloud_mirror_file_async(L"art_taken.txt"); // submits a second callback unless the first is live
            s2m_vault::vault_test_pause_cloud_worker(false);
            const bool landed =
                wait_until([&] { return fs::exists(metaDir / "taken.sav") && fs::exists(metaDir / "art_taken.sav"); });
            flush(); // waits for every submitted callback, so the count below is final
            const int callbacks = s2m_vault::vault_test_cloud_worker_callbacks() - baseCallbacks;
            check(started && landed && callbacks == 1,
                  "mirror-worker: two ledger enqueues run on one worker callback, and the second still lands");
        }

        // 3d. The directory GC never interleaves with an envelope write or delete (it runs with the file lock held),
        // and removes a read-only orphan envelope or stash backup like any other.
        {
            flush();
            std::error_code gec;
            fs::remove_all(metaDir, gec);
            fs::create_directories(metaDir, gec);
            putSav("6D6D6D6D6D6D6D6D6D6D6D6D6D6D6D6D", "SAV_D");
            const uint64_t base = nowMs();
            std::vector<fs::path> orphans;
            for (int i = 0; i < 7; ++i)
            {
                char g[40];
                std::snprintf(g, sizeof g, "7E7E7E7E7E7E7E7E7E7E7E7E7E7E7E%02X", i + 1);
                const fs::path p = metaPathOf(g);
                raw_write_atomic(p, "x");
                check(setMtime(p, base - 100000ULL * static_cast<uint64_t>(i + 1)),
                      "meta-gc: setup sets an orphan's age");
                orphans.push_back(p);
            }
            const fs::path bak = metaDir / "nola_stash_bak_7F7F7F7F7F7F7F7F7F7F7F7F7F7F7F7F.txt";
            raw_write_atomic(bak, "1000\thost\t1\tS1;1|Old\n");
            for (size_t i : {size_t(5), size_t(6)})
                SetFileAttributesW(orphans[i].c_str(), FILE_ATTRIBUTE_READONLY);
            SetFileAttributesW(bak.c_str(), FILE_ATTRIBUTE_READONLY);
            int gcRuns = 0, gcUnlocked = 0;
            s2m_vault::vault_test_gc_runs(gcRuns, gcUnlocked);
            enqueueFresh("6C6C6C6C6C6C6C6C6C6C6C6C6C6C6C6C", 1);
            s2m_vault::vault_test_gc_runs(gcRuns, gcUnlocked);
            check(gcRuns >= 1 && gcUnlocked == 0,
                  "meta-gc: every directory scan runs with the NolaMeta file lock held");
            bool keptNewest = true;
            for (size_t i = 0; i < 4; ++i)
                keptNewest = keptNewest && fs::exists(orphans[i]);
            check(keptNewest && fs::exists(metaPathOf("6C6C6C6C6C6C6C6C6C6C6C6C6C6C6C6C")),
                  "meta-gc: the newest orphan envelopes and the fresh one are kept");
            check(!fs::exists(orphans[4]) && !fs::exists(orphans[5]) && !fs::exists(orphans[6]),
                  "meta-gc: older orphan envelopes are removed, read-only ones included");
            check(!fs::exists(bak), "meta-gc: a read-only orphan stash backup is removed");
        }

        // 3a. The rewrite keeps the host's own fresh record, not the one loaded with the previous save.
        {
            G.mockPawnReady = true;
            G.mockRadiation = 42.0f;
            const std::string gh0 = "5A2A5A2A5A2A5A2A5A2A5A2A5A2A5A2A";
            enqueueFresh(gh0, 1);
            mt::EnvEnvelope h0;
            const bool haveHost = readMeta(gh0, h0) && !h0.header.host_ckey.empty() &&
                                  h0.players.count(h0.header.host_ckey) &&
                                  h0.players[h0.header.host_ckey].radiation == 42.0f;
            check(haveHost, "meta-rewrite: setup captures the host's own record");
            const std::string hostKey = h0.header.host_ckey;

            // A previous save whose envelope holds an older host record, loaded into the shadow.
            const std::string gOldHost = "5A3A5A3A5A3A5A3A5A3A5A3A5A3A5A3A";
            mt::EnvEnvelope old;
            old.header.hguid = gOldHost;
            old.header.cid = "campN";
            mt::EnvPlayer oldHost;
            oldHost.ckey = hostKey;
            oldHost.radiation = 7.0f;
            old.players[hostKey] = oldHost;
            auto ob = mt::encode_envelope(old);
            raw_write_atomic(metaPathOf(gOldHost),
                             std::string_view(reinterpret_cast<const char *>(ob.data()), ob.size()));
            s2m_vault::host_on_load(gOldHost);
            s2m_vault::host_set_timeline("campN", 10, false);
            send_vb("P|" + std::to_string(++seqCtr) + "|" + gOldHost + "|" + ckey);

            const std::string gNew = "5A4A5A4A5A4A5A4A5A4A5A4A5A4A5A4A";
            s2m_vault::host_on_enqueue_save(gNew, nullptr, 0);
            flush();
            send_vb("S|36|" + gNew + "|" + ckey + "|0/1|V1|5|100;I|1|HostSid");
            flush();
            mt::EnvEnvelope hn;
            check(readMeta(gNew, hn) && hn.players.count(hostKey) && hn.players[hostKey].radiation == 42.0f &&
                      hn.players.count(ckey) && hn.players[ckey].money == 5,
                  "meta-rewrite: the rewrite keeps the host's fresh record over the loaded older one");
            G.mockPawnReady = false;
            G.mockRadiation = 0.0f;
        }

        // 3c. Slots belong to the host session and are bounded.
        {
            const std::string gr = "5A1A5A1A5A1A5A1A5A1A5A1A5A1A5A1A";
            enqueueFresh(gr, 2);
            G.roleCb("host", "client");
            G.roleCb("client", "host");
            clearLogs();
            Sleep(20);
            putSav(gr, "SAV_AFTER_ROLE_CHANGE");
            s2m_vault::host_on_save(gr);
            send_vb("S|35|" + gr + "|" + ckey + "|0/1|V1|5|100;I|1|RoleSid");
            flush();
            mt::EnvEnvelope er;
            check(readMeta(gr, er) && !er.header.stamped() && !sawLog("vault.meta_stamp ok=1") &&
                      !sawLog("vault.meta_rewrite"),
                  "meta-slots: a role change drops the save slots (no stamp or rewrite of the previous session)");

            auto guidN = [](int i) {
                char b[40];
                std::snprintf(b, sizeof b, "%02XCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC", i);
                return std::string(b);
            };
            freshTimeline();
            for (int i = 0; i < 70; ++i)
            {
                putSav(guidN(i), "SAV_SLOT_CAP");
                s2m_vault::host_on_enqueue_save(guidN(i), nullptr, 0);
                if (i % 8 == 7)
                    flush();
            }
            flush();
            Sleep(20);
            putSav(guidN(0), "SAV_SLOT_CAP_LANDED_LATER");
            putSav(guidN(69), "SAV_SLOT_CAP_LANDED_LATER");
            s2m_vault::host_on_save(guidN(0));
            s2m_vault::host_on_save(guidN(69));
            flush();
            mt::EnvEnvelope eFirst, eLast;
            check(readMeta(guidN(0), eFirst) && !eFirst.header.stamped() && readMeta(guidN(69), eLast) &&
                      eLast.header.stamped(),
                  "meta-slots: past the slot cap the oldest settled slots are evicted, recent ones keep working");
        }

        // 4. Two enqueues of one slot before the write lands: only the newest reaches the disk.
        {
            const std::string g = "5D5D5D5D5D5D5D5D5D5D5D5D5D5D5D5D";
            freshTimeline();
            clearLogs();
            pushInv(100);
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            pushInv(250);
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            flush();
            std::vector<uint64_t> seqs;
            {
                std::lock_guard<std::mutex> lk(G.logMu);
                for (const auto &l : G.logs)
                    if (l.find("vault.enqueue_save save=5D5D5D5D") != std::string::npos)
                    {
                        const size_t at = l.find("seq=");
                        seqs.push_back(std::strtoull(l.c_str() + at + 4, nullptr, 10));
                    }
            }
            mt::EnvEnvelope e;
            check(seqs.size() == 2 && seqs[1] > seqs[0] && readMeta(g, e) && e.header.enq_seq == seqs[1] &&
                      e.players[ckey].money == 250,
                  "meta-order: the newer enqueue of a slot is what lands; the older envelope never overwrites it");
        }

        // 5. Unstamped envelopes against the .sav write time (never the meta file's mtime).
        {
            const std::string gOld = "6A6A6A6A6A6A6A6A6A6A6A6A6A6A6A6A";
            putSav(gOld, "PREVIOUS_VERSION_OF_SLOT");
            setMtime(dataDir / (gOld + ".sav"), nowMs() - 600000);
            enqueueFresh(gOld, 1);
            loadChecked(gOld);
            check(rejected(gOld, "sav_before_meta"),
                  "meta-load: an unstamped meta whose slot still holds a much older .sav is stale (reused slot)");

            const std::string gLate = "6B6B6B6B6B6B6B6B6B6B6B6B6B6B6B6B";
            putSav(gLate, "MUCH_LATER_VERSION");
            setMtime(dataDir / (gLate + ".sav"), nowMs() + 600000);
            enqueueFresh(gLate, 1);
            clearLogs();
            s2m_vault::host_on_save(gLate);
            flush();
            mt::EnvEnvelope le;
            check(sawLog("vault.meta_stamp ok=0 save=6B6B6B6B why=outside_window") && readMeta(gLate, le) &&
                      !le.header.stamped(),
                  "meta-stamp: a .sav outside the enqueue window is not stamped onto the envelope");
            loadChecked(gLate);
            check(rejected(gLate, "sav_after_window"),
                  "meta-load: an unstamped meta paired with a .sav written much later is stale");

            const std::string gOk = "6C6C6C6C6C6C6C6C6C6C6C6C6C6C6C6C";
            enqueueFresh(gOk, 1);
            putSav(gOk, "LANDED_AFTER_ENQUEUE");
            loadChecked(gOk);
            check(accepted(), "meta-load: an unstamped meta with a .sav written inside the window is accepted");

            const std::string gAsync = "6D6D6D6D6D6D6D6D6D6D6D6D6D6D6D6D";
            enqueueFresh(gAsync, 1);
            putSav(gAsync, "LANDED_BEFORE_META_FILE");
            setMtime(metaPathOf(gAsync), nowMs() + 3600000); // meta file written long after the .sav
            loadChecked(gAsync);
            check(accepted(), "meta-load: a meta file newer than the .sav is still accepted by its own enqueue time");

            // Envelopes written by older builds carry no enq_seq and the same constant unix_ms whatever the save
            // time (real files: 1796805744000), so only the file times can tell whether the slot was overwritten
            // after the meta was written.
            auto legacyFixture = [&](const std::string &g, uint64_t savAtMs, uint64_t metaAtMs) {
                mt::EnvEnvelope legacy;
                legacy.header.hguid = g;
                legacy.header.cid = "campN";
                legacy.header.unix_ms = 1796805744000ULL;
                legacy.world.loot_taken = "loot_SAVE\n";
                auto lb = mt::encode_envelope(legacy);
                raw_write_atomic(metaPathOf(g), std::string_view(reinterpret_cast<const char *>(lb.data()), lb.size()));
                putSav(g, "LEGACY_SAV");
                setMtime(dataDir / (g + ".sav"), savAtMs);
                setMtime(metaPathOf(g), metaAtMs);
                freshTimeline();
                loadChecked(g);
            };
            const uint64_t t0 = nowMs() - 3600000;
            // A slot whose meta was written 7.5 minutes after its .sav and never overwritten since.
            const std::string gLegKeep = "6E6E6E6E6E6E6E6E6E6E6E6E6E6E6E6E";
            legacyFixture(gLegKeep, t0, t0 + 459000);
            check(accepted(), "meta-load: a legacy envelope whose .sav is older than the meta file is kept");
            // A reused slot: the meta is a day old, the .sav was overwritten afterwards.
            const std::string gLegReused = "6F6F6F6F6F6F6F6F6F6F6F6F6F6F6F6F";
            legacyFixture(gLegReused, t0, t0 - 86400000);
            check(rejected(gLegReused, "legacy_sav_after_meta"),
                  "meta-load: a legacy envelope whose slot was overwritten after the meta was written is stale");
        }

        // 6. Stamped envelopes: exact match, copied file, mismatch.
        {
            const std::string g = "7A7A7A7A7A7A7A7A7A7A7A7A7A7A7A7A";
            enqueueFresh(g, 5);
            putSav(g, "CONTENT_V1_AAAA");
            s2m_vault::host_on_save(g);
            flush();
            mt::EnvEnvelope e;
            check(readMeta(g, e) && e.header.stamped(), "meta-load: setup stamped envelope");
            const uint64_t stampedAt = e.header.sav_mtime_ms;

            loadChecked(g);
            check(accepted(), "meta-load: a matching stamp loads as exact");

            putSav(g, "CONTENT_V1_AAAA");
            setMtime(dataDir / (g + ".sav"), stampedAt + 3600000);
            loadChecked(g);
            check(accepted(), "meta-load: the same bytes with a new mtime (copied slot) still match by hash");

            putSav(g, "CONTENT_V3_BBBB");
            setMtime(dataDir / (g + ".sav"), stampedAt + 60000);
            loadChecked(g);
            check(rejected(g, "stamp_hash"), "meta-load: same size, different bytes: stale, ledgers untouched");

            putSav(g, "CONTENT_V2_LONGER_THAN_V1");
            loadChecked(g);
            check(rejected(g, "stamp_size"), "meta-load: a different size is stale, shadow cleared, ledgers untouched");
        }

        // 7. Invalidation only where the envelope cannot be written but the path is known.
        {
            const std::string g = "8A8A8A8A8A8A8A8A8A8A8A8A8A8A8A8A";
            mt::EnvEnvelope old;
            old.header.hguid = g;
            old.header.unix_ms = nowMs();
            auto ob = mt::encode_envelope(old);
            raw_write_atomic(metaPathOf(g), std::string_view(reinterpret_cast<const char *>(ob.data()), ob.size()));
            G.flagsI["hostinvsave"] = 0;
            clearLogs();
            s2m_vault::host_on_enqueue_save("bad token!", nullptr, 0);
            flush();
            check(fs::exists(metaPathOf(g)) && sawLog("vault.enqueue_skip why=bad_token") &&
                      !sawLog("vault.meta_invalidate"),
                  "meta-invalidate: a bad token never invalidates");
            clearLogs();
            G.isHost = false;
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            G.isHost = true;
            flush();
            check(fs::exists(metaPathOf(g)) && sawLog("vault.enqueue_skip why=not_host") &&
                      !sawLog("vault.meta_invalidate"),
                  "meta-invalidate: not host never invalidates");
            clearLogs();
            {
                uint8_t desc[0x20] = {};
                auto okGuid = [](const uint8_t *, char out[33]) {
                    std::memcpy(out, "8A8A8A8A8A8A8A8A8A8A8A8A8A8A8A8A", 33);
                    return true;
                };
                auto failGuid = [](const uint8_t *, char[33]) { return false; };
                s2m_vault::host_on_slm_enqueue(desc, nullptr, false, false, okGuid);
                s2m_vault::host_on_slm_enqueue(desc, nullptr, false, true, failGuid);
            }
            flush();
            check(fs::exists(metaPathOf(g)) && sawLog("why=not_game_thread") && sawLog("why=guid_read_fail") &&
                      !sawLog("vault.meta_invalidate"),
                  "meta-invalidate: off the game thread and GUID read failures never invalidate");
            clearLogs();
            const std::string keepDir = G.saveApiDir;
            G.saveApiDir.clear();
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            G.saveApiDir = keepDir;
            flush();
            check(fs::exists(metaPathOf(g)) && sawLog("vault.enqueue_skip why=no_host_root") &&
                      !sawLog("vault.meta_invalidate"),
                  "meta-invalidate: no host root never invalidates");
            clearLogs();
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            flush();
            check(!fs::exists(metaPathOf(g)) && sawLog("vault.meta_invalidate save=8A8A8A8A why=disabled"),
                  "meta-invalidate: hosting with a valid token and root but the feature off deletes the stale meta");
            G.flagsI["hostinvsave"] = 1;

            // A failed first write must not leave the previous save's envelope behind (read-only target here).
            const std::string gw = "8B8B8B8B8B8B8B8B8B8B8B8B8B8B8B8B";
            mt::EnvEnvelope prev;
            prev.header.hguid = gw;
            prev.header.unix_ms = nowMs();
            auto pb = mt::encode_envelope(prev);
            raw_write_atomic(metaPathOf(gw), std::string_view(reinterpret_cast<const char *>(pb.data()), pb.size()));
            SetFileAttributesW(metaPathOf(gw).c_str(), FILE_ATTRIBUTE_READONLY);
            freshTimeline();
            clearLogs();
            s2m_vault::host_on_enqueue_save(gw, nullptr, 0);
            flush();
            check(sawLog("vault.meta_write ok=0 save=8B8B8B8B") &&
                      sawLog("vault.meta_invalidate save=8B8B8B8B why=write_failed") && !fs::exists(metaPathOf(gw)),
                  "meta-invalidate: a failed first meta write removes the older save's envelope");

            // A failed rewrite of an envelope that already landed keeps that same-save file.
            const std::string gr = "8C8C8C8C8C8C8C8C8C8C8C8C8C8C8C8C";
            enqueueFresh(gr, 7);
            check(fs::exists(metaPathOf(gr)), "meta-invalidate: setup landed envelope");
            SetFileAttributesW(metaPathOf(gr).c_str(), FILE_ATTRIBUTE_READONLY);
            clearLogs();
            send_vb("S|41|" + gr + "|" + ckey + "|0/1|V1|1|100;I|1|Medkit");
            flush();
            const bool kept = fs::exists(metaPathOf(gr));
            check(kept && sawLog("vault.meta_write ok=0 save=8C8C8C8C") && !sawLog("vault.meta_invalidate"),
                  "meta-invalidate: a failed rewrite of the same save's envelope keeps the file");
            SetFileAttributesW(metaPathOf(gr).c_str(), FILE_ATTRIBUTE_NORMAL);
        }

        // 8. Rolling copies of the co-op data file: rotation, local-only extension, damaged files never kept.
        auto envMoney = [&](const fs::path &p) -> int64_t {
            std::string bin;
            mt::EnvEnvelope e;
            if (!raw_read_all(p, bin) ||
                !mt::decode_envelope(
                    std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(bin.data()), bin.size()), e) ||
                !e.players.count(ckey))
                return -1;
            return e.players[ckey].money;
        };
        // A save as the game writes it: the envelope at enqueue, then the .sav, then the stamp that proves the two
        // belong together.
        auto saveStamped = [&](const std::string &g, int64_t m) {
            enqueueFresh(g, m);
            putSav(g, "SAV_" + std::to_string(m));
            s2m_vault::host_on_save(g);
            flush();
        };
        {
            const std::string g = "91919191919191919191919191919191";
            auto copyOf = [&](size_t n) { return metaDir / ("nola_" + g + ".bak" + std::to_string(n)); };
            for (int64_t m : {100, 200, 300, 400, 500})
                saveStamped(g, m);
            check(envMoney(metaPathOf(g)) == 500 && envMoney(copyOf(1)) == 400 && envMoney(copyOf(2)) == 300 &&
                      envMoney(copyOf(3)) == 200 && !fs::exists(copyOf(4)),
                  "meta-backup: the last three versions are kept, newest first, the fourth is dropped");
            size_t savNamed = 0;
            for (const auto &de : fs::directory_iterator(metaDir, ec))
            {
                const std::string fn = de.path().filename().string();
                if (fn.rfind("nola_" + g, 0) == 0 && de.path().extension() == ".sav")
                    ++savNamed;
            }
            check(savNamed == 1, "meta-backup: copies use a non-.sav extension, so only the live file is a .sav");

            // A damaged live file must not push a good copy out.
            raw_write_atomic(metaPathOf(g), "damaged envelope bytes");
            enqueueFresh(g, 600);
            check(envMoney(metaPathOf(g)) == 600 && envMoney(copyOf(1)) == 400 && envMoney(copyOf(2)) == 300 &&
                      envMoney(copyOf(3)) == 200,
                  "meta-backup: an undecodable live file is not rotated into the copies");

            // The envelope written at enqueue has no stamp yet: it is replaced without taking a slot.
            enqueueFresh(g, 700);
            check(envMoney(metaPathOf(g)) == 700 && envMoney(copyOf(1)) == 400 && envMoney(copyOf(2)) == 300,
                  "meta-backup: an unstamped envelope is not kept when it is replaced");
            putSav(g, "SAV_700");
            s2m_vault::host_on_save(g);
            flush();
            enqueueFresh(g, 800);
            check(envMoney(metaPathOf(g)) == 800 && envMoney(copyOf(1)) == 700 && envMoney(copyOf(2)) == 400,
                  "meta-backup: once stamped, the envelope is kept when the next save replaces it");

            // Rewriting the same bytes adds nothing.
            std::string same;
            raw_read_all(metaPathOf(g), same);
            const int64_t before1 = envMoney(copyOf(1));
            mt::EnvEnvelope again;
            check(mt::decode_envelope(
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(same.data()), same.size()), again),
                  "meta-backup: setup decodes the live file");
            check(s2m_vault::meta_backup::rotate_before_write(
                      metaPathOf(g),
                      std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(same.data()), same.size())) == false &&
                      envMoney(copyOf(1)) == before1,
                  "meta-backup: a write that repeats the live file's bytes makes no copy");
        }

        // 8b. Which copy is used: newest first, only one proven to belong to the .sav on disk.
        {
            const std::string g = "92929292929292929292929292929292";
            const std::string savBytes = "FALLBACK_SAV_BYTES_01";
            struct Stamp
            {
                uint64_t size, mtime, hash;
            };
            auto resetFiles = [&] {
                for (const auto &de : fs::directory_iterator(metaDir, ec))
                    if (de.path().filename().string().rfind("nola_" + g, 0) == 0)
                        fs::remove(de.path(), ec);
                putSav(g, savBytes);
            };
            auto goodStamp = [&] {
                return Stamp{savBytes.size(), mtimeOf(dataDir / (g + ".sav")),
                             nola::hash::xxh64(savBytes.data(), savBytes.size())};
            };
            auto copyOf = [&](size_t n) { return metaDir / ("nola_" + g + ".bak" + std::to_string(n)); };
            // A copy at `p` holding `money`; `st` null = unstamped with the enqueue time `enqAt`.
            auto putEnvFile = [&](const fs::path &p, int64_t money, const Stamp *st, uint64_t enqAt = 0) {
                mt::EnvEnvelope e;
                e.header.hguid = g;
                e.header.unix_ms = enqAt ? enqAt : nowMs();
                e.header.enq_seq = 1;
                if (st)
                {
                    e.header.sav_size = st->size;
                    e.header.sav_mtime_ms = st->mtime;
                    e.header.sav_hash = st->hash;
                }
                mt::EnvPlayer ep;
                ep.ckey = ckey;
                ep.money = money;
                e.players[ckey] = ep;
                auto b = mt::encode_envelope(e);
                raw_write_atomic(p, std::string_view(reinterpret_cast<const char *>(b.data()), b.size()));
            };
            auto loadsMoney = [&](int64_t want) {
                loadChecked(g);
                int64_t money = 0;
                int fk = 0, lk = 0;
                return sawLog("vault.meta_load ok=1") && s2m_vault::host_env_player_snapshot(g, ckey, money, fk, lk) &&
                       money == want;
            };
            auto wrongSize = [&](Stamp s) {
                s.size += 1;
                return s;
            };

            resetFiles();
            Stamp ok = goodStamp();
            raw_write_atomic(metaPathOf(g), "not an envelope");
            putEnvFile(copyOf(1), 11, nullptr); // unstamped (written at enqueue): never proof enough
            putEnvFile(copyOf(2), 22, &ok);
            putEnvFile(copyOf(3), 33, &ok);
            check(loadsMoney(22) && sawLog("vault.meta_backup act=used save=92929292 slot=2 why=undecodable"),
                  "meta-backup: an undecodable file falls back to the newest copy whose stamp matches the .sav");

            resetFiles();
            // The live file is stamped for another version of the slot: stale.
            const Stamp bad = wrongSize(ok);
            putEnvFile(metaPathOf(g), 1, &bad);
            raw_write_atomic(copyOf(1), "damaged copy");
            putEnvFile(copyOf(2), 22, &ok);
            putEnvFile(copyOf(3), 33, &ok);
            check(loadsMoney(22) && sawLog("vault.meta_stale save=92929292") &&
                      sawLog("vault.meta_backup act=used save=92929292 slot=2 why=stale"),
                  "meta-backup: a stale live file falls back too, skipping an undecodable copy");

            resetFiles();
            putEnvFile(copyOf(1), 11, &ok);
            putEnvFile(copyOf(2), 22, &ok);
            raw_write_atomic(metaPathOf(g), "not an envelope");
            check(loadsMoney(11) && sawLog("slot=1 "), "meta-backup: the newest matching copy wins over an older one");

            resetFiles();
            putEnvFile(metaPathOf(g), 1, &bad);
            putEnvFile(copyOf(1), 11, &bad);
            putEnvFile(copyOf(3), 33, &bad);
            Stamp moved = ok;
            moved.mtime += 5000; // same size and bytes, written at another time: the hash proves it
            putEnvFile(copyOf(2), 22, &moved);
            check(loadsMoney(22) && sawLog("vault.meta_backup act=used save=92929292 slot=2 why=stale"),
                  "meta-backup: a copy with the right size and hash is accepted although its write time differs");

            resetFiles();
            putEnvFile(metaPathOf(g), 1, &bad);
            putEnvFile(copyOf(1), 11, &bad);
            putEnvFile(copyOf(2), 22, &bad);
            putEnvFile(copyOf(3), 33, &bad);
            clearLogs();
            s2m_vault::host_on_load(g);
            check(sawLog("vault.meta_backup act=none save=92929292 why=stale") && !sawLog("vault.meta_load ok=1") &&
                      !sawLog("vault.meta_backup act=used"),
                  "meta-backup: when no copy matches the .sav the load goes on without an envelope");

            resetFiles();
            putEnvFile(copyOf(1), 11, &ok);
            clearLogs();
            s2m_vault::host_on_load(g);
            check(!sawLog("vault.meta_backup") && !sawLog("vault.meta_load ok=1"),
                  "meta-backup: a missing live file is not a failure: copies are not brought back");

            resetFiles();
            putEnvFile(copyOf(1), 11, &ok);
            putEnvFile(copyOf(2), 22, &ok);
            raw_write_atomic(metaPathOf(g), "not an envelope");
            clearLogs();
            check(s2m_vault::host_meta_ready(g) && !sawLog("vault.meta_backup"),
                  "meta-backup: a quiet readiness probe sees the copy without logging it");
        }

        // 8c. The store-aware GC keeps the copies bounded and drops those of saves that are gone.
        {
            const std::string gKeep = "93939393939393939393939393939393";
            const std::string gGone = "94949494949494949494949494949494";
            const std::string gOnlySav = "95959595959595959595959595959595";
            const std::string gTrig = "96969696969696969696969696969696";
            auto copyOf = [&](const std::string &g, size_t n) {
                return metaDir / ("nola_" + g + ".bak" + std::to_string(n));
            };
            putSav(gKeep, "KEEP_SAV");
            putSav(gOnlySav, "ONLY_SAV");
            mt::EnvEnvelope e;
            e.header.hguid = gKeep;
            e.header.unix_ms = nowMs();
            auto b = mt::encode_envelope(e);
            const std::string_view bv(reinterpret_cast<const char *>(b.data()), b.size());
            raw_write_atomic(metaPathOf(gKeep), bv);
            for (size_t n = 1; n <= 5; ++n)
                raw_write_atomic(copyOf(gKeep, n), bv);
            raw_write_atomic(copyOf(gGone, 1), bv);
            raw_write_atomic(copyOf(gOnlySav, 1), bv);
            clearLogs();
            enqueueFresh(gTrig, 1); // any envelope write runs the directory GC
            check(fs::exists(copyOf(gKeep, 1)) && fs::exists(copyOf(gKeep, 3)) && !fs::exists(copyOf(gKeep, 4)) &&
                      !fs::exists(copyOf(gKeep, 5)),
                  "meta-backup-gc: more than three copies of one save are trimmed");
            check(!fs::exists(copyOf(gGone, 1)) && sawLog("vault.meta_gc ") && sawLog("copies="),
                  "meta-backup-gc: copies of a save with neither a .sav nor an envelope are deleted");
            check(fs::exists(copyOf(gOnlySav, 1)), "meta-backup-gc: copies stay while the save's .sav exists");
        }

        // 8d. Turning the feature off removes the envelope and with it the copies.
        {
            const std::string g = "97979797979797979797979797979797";
            for (int64_t m : {1, 2})
                saveStamped(g, m);
            check(fs::exists(metaDir / ("nola_" + g + ".bak1")), "meta-backup-off: setup has a copy");
            G.flagsI["hostinvsave"] = 0;
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            flush();
            G.flagsI["hostinvsave"] = 1;
            check(!fs::exists(metaPathOf(g)) && !fs::exists(metaDir / ("nola_" + g + ".bak1")),
                  "meta-backup-off: a deliberate removal leaves no copy a later load could bring back");
        }

        // 9. A later #VS record without quickslots keeps the ones the host holds; a new set replaces them.
        {
            const std::string g = "98989898989898989898989898989898";
            auto pushQuick = [&](int64_t money, bool known, std::array<std::string, 4> q) {
                mt::EnvPlayer ep;
                ep.ckey = ckey;
                ep.money = money;
                ep.quick_known = known;
                ep.quick = q;
                std::vector<uint8_t> bin = mt::encode_player_blob(ep);
                std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
                x0::Snap sn;
                G.vsConsumer("I|" + std::to_string(++seqCtr) + "|campN|" + ckey + "|0/1|" + b64, sn, 0);
            };
            auto envQuick = [&](mt::EnvPlayer &out) {
                mt::EnvEnvelope e;
                if (!readMeta(g, e) || !e.players.count(ckey))
                    return false;
                out = e.players[ckey];
                return true;
            };
            freshTimeline();
            pushQuick(10, true, {"MedkitSid", "BandageSid", "", ""});
            pushQuick(20, false, {});
            writeTaken("loot_SAVE");
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            flush();
            mt::EnvPlayer got;
            check(envQuick(got) && got.money == 20 && got.quick_known &&
                      got.quick == std::array<std::string, 4>({"MedkitSid", "BandageSid", "", ""}),
                  "quick-merge: a #VS record that carries no quickslots keeps the earlier ones");
            freshTimeline();
            pushQuick(30, true, {"", "", "", "GrenadeSid"});
            s2m_vault::host_on_enqueue_save(g, nullptr, 0);
            flush();
            check(envQuick(got) && got.money == 30 && got.quick_known &&
                      got.quick == std::array<std::string, 4>({"", "", "", "GrenadeSid"}),
                  "quick-merge: a record with quickslots replaces them, empty slots included");
        }
    }

    // -------------------------------------------------------------------------
    // Quickslots in the player record: encoding and older readers
    // -------------------------------------------------------------------------
    {
        namespace mt = s2m_vault::meta;
        mt::EnvPlayer p;
        p.ckey = "quickKey";
        p.money = 321;
        p.x = 1.5;
        p.worn.push_back({3, 1, "ArmorSid"});
        p.pack.push_back({2, "MedkitSid"});
        p.quick_known = true;
        p.quick = {"MedkitSid", "", "GrenadeSid", "BandageSid"};
        const std::vector<uint8_t> withQuick = mt::encode_player_blob(p);
        mt::EnvPlayer back;
        check(mt::decode_player_blob(withQuick, back) && back.quick_known && back.quick == p.quick &&
                  back.money == 321 && back.worn.size() == 1 && back.pack.size() == 1,
              "quick-meta: the four quickslots round-trip, an empty slot stays in its place");

        mt::EnvPlayer none = p;
        none.quick = {};
        mt::EnvPlayer noneBack;
        check(mt::decode_player_blob(mt::encode_player_blob(none), noneBack) && noneBack.quick_known &&
                  noneBack.quick == std::array<std::string, 4>{},
              "quick-meta: four empty slots stay known, which is not the same as not captured");

        mt::EnvPlayer plain = p;
        plain.quick_known = false;
        plain.quick = {};
        const std::vector<uint8_t> withoutQuick = mt::encode_player_blob(plain);
        mt::EnvPlayer plainBack;
        check(mt::decode_player_blob(withoutQuick, plainBack) && !plainBack.quick_known &&
                  plainBack.quick == std::array<std::string, 4>{} && plainBack.money == 321,
              "quick-meta: a record written without the tag decodes with empty, unknown quickslots");

        // A reader built before the tag existed: it skips tags it does not know and must see the same record.
        struct OldRead
        {
            std::string ckey;
            int64_t money = 0;
            double x = 0;
            size_t worn = 0, pack = 0;
            bool eof = false;
            std::vector<uint16_t> tags;
        };
        auto oldDecode = [](std::span<const uint8_t> buf) {
            OldRead o;
            nola::tlv::Reader r(buf);
            uint16_t tag = 0;
            std::span<const uint8_t> val;
            while (r.next(tag, val))
            {
                o.tags.push_back(tag);
                switch (tag)
                {
                case mt::kPlrCkey:
                    o.ckey.assign(nola::tlv::Reader::as_str(val));
                    break;
                case mt::kPlrMoney:
                    (void)nola::tlv::Reader::as_i64(val, o.money);
                    break;
                case mt::kPlrX:
                    (void)nola::tlv::Reader::as_f64(val, o.x);
                    break;
                case mt::kPlrWornItem:
                    ++o.worn;
                    break;
                case mt::kPlrPackItem:
                    ++o.pack;
                    break;
                default:
                    break; // an unknown tag is skipped
                }
            }
            o.eof = r.eof();
            return o;
        };
        const OldRead oNew = oldDecode(withQuick);
        const OldRead oOld = oldDecode(withoutQuick);
        check(std::count(oNew.tags.begin(), oNew.tags.end(), mt::kPlrQuick) == 1 &&
                  std::count(oOld.tags.begin(), oOld.tags.end(), mt::kPlrQuick) == 0 && oNew.eof && oOld.eof &&
                  oNew.ckey == oOld.ckey && oNew.money == oOld.money && oNew.x == oOld.x && oNew.worn == oOld.worn &&
                  oNew.pack == oOld.pack && oNew.money == 321 && oNew.worn == 1 && oNew.pack == 1,
              "quick-meta: a reader that does not know the tag skips it and reads every other field unchanged");
        check(mt::kPlrQuick > mt::kPlrSeq, "quick-meta: the tag is new (above every tag an older build writes)");

        // Whole envelope: the tag rides inside the player section and the envelope still decodes.
        mt::EnvEnvelope env;
        env.header.hguid = "AAAA";
        env.players["quickKey"] = p;
        mt::EnvEnvelope envBack;
        check(mt::decode_envelope(mt::encode_envelope(env), envBack) && envBack.players.count("quickKey") &&
                  envBack.players["quickKey"].quick == p.quick,
              "quick-meta: an envelope carries the quickslots of each player");
    }

    // -------------------------------------------------------------------------
    // Client: own quickslots, profile classes, host copies of player data
    // -------------------------------------------------------------------------
    reset_env(root / "clientquick");
    {
        namespace mt = s2m_vault::meta;
        const fs::path rq = root / "clientquick";
        const fs::path cliData = rq / "saved" / "STEAM" / "SaveGamesNOLA" / "Client" / "Data";
        G.saveApiDir = (rq / "saved").string();
        fs::create_directories(cliData, ec);
        fs::create_directories(rq / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data", ec);
        fs::create_directories(rq / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta", ec);
        G.saveFolder = L"SaveGamesNOLA\\Client";
        G.oodleReady = true;
        G.peers[0].id = "peerA";
        s2m_vault::vault_test_set_quick_reader(&test_quick_reader);
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        G.mockPawnReady = true;
        G.mockEqIds.assign(17, 0);
        s2x_is::Inst bag{};
        bag.uid = 801;
        bag.n = 2;
        bag.st.sid = "Bandage";
        G.mockPawnItems = {bag};
        G.profileClasses.clear();
        G.profiles.clear();
        G.hostCopyHashes.clear();
        G.profileStores = 0;
        G.mockModSubCapture.clear();
        x0::Snap sn;
        auto nowUnixMs = [] { return static_cast<uint64_t>(unix_now_s() * 1000.0); };
        auto putSavFile = [&](const char *name, const std::string &raw, uint64_t ageMs) {
            raw_write_atomic(cliData / name, make_sav(raw));
            if (ageMs)
                set_file_mtime_unix_ms(cliData / name, nowUnixMs() - ageMs);
        };
        auto tickFlush = [&](double dt) {
            G.nowS += dt;
            G.vaultTick();
            s2m_vault::vault_flush_sync();
        };
        // Drains the client's #VS stream, acking every packet: the last player record and mod blob it carried.
        struct Vs
        {
            std::optional<mt::EnvPlayer> inv;
            std::string mods;
            bool haveMods = false;
            std::string invPkt;
        };
        auto drainVs = [&] {
            Vs out;
            for (int i = 0; i < 8; ++i)
            {
                const std::string pkt = G.vsProducer ? G.vsProducer() : std::string();
                if (pkt.empty())
                    break;
                std::vector<std::string> f;
                size_t at = 0;
                for (int k = 0; k < 5; ++k)
                {
                    const size_t e = pkt.find('|', at);
                    if (e == std::string::npos)
                        return out;
                    f.push_back(pkt.substr(at, e - at));
                    at = e + 1;
                }
                std::vector<uint8_t> raw;
                (void)x0::modsub::b64url_decode(pkt.substr(at), raw);
                if (f[0] == "I")
                {
                    mt::EnvPlayer ep;
                    if (mt::decode_player_blob(raw, ep))
                        out.inv = ep;
                    out.invPkt = pkt;
                }
                else
                {
                    out.mods.assign(raw.begin(), raw.end());
                    out.haveMods = true;
                }
                G.vaConsumer("VSA|" + f[0] + "|" + f[1] + "|0", sn);
            }
            return out;
        };

        // 10. A save the client wrote after joining supplies its quickslots; an older one is not this session's.
        G.nowS = 1000.0;
        putSavFile("old.sav", "QUICK|OldA|OldB|OldC|OldD", 60000);
        tickFlush(0.0);
        std::array<std::string, 4> got;
        check(!vault_log_has("vault.quick act=capture") && !s2m_vault::own_quick_for_load(got),
              "quick-capture: a save written before the join is not read");
        const Vs v0 = drainVs();
        check(v0.inv && !v0.inv->quick_known,
              "quick-record: before the client has a save of its own the record carries no quickslots");
        const std::string ckeyC = v0.inv ? v0.inv->ckey : std::string();

        Sleep(20);
        putSavFile("a.sav", "QUICK|SidA||SidC|SidD", 0);
        tickFlush(5.0);
        const std::array<std::string, 4> wantA = {"SidA", "", "SidC", "SidD"};
        check(vault_log_has("vault.quick act=capture src=save") && vault_log_has("set=3") &&
                  s2m_vault::own_quick_for_load(got) && got == wantA && vault_log_has("vault.quick act=serve src=own"),
              "quick-capture: the newest save written since the join is read; slots keep their place");
        G.nowS += 2.0;
        G.vaultTick();
        const Vs v1 = drainVs();
        check(v1.inv && v1.inv->quick_known && v1.inv->quick == wantA,
              "quick-record: the next #VS record carries the quickslots");

        // A save that does not parse is retried a few times, then left; the last good result stands.
        vault_clear_logs();
        Sleep(20);
        putSavFile("b.sav", "GARBAGE-GARBAGE-GARBAGE", 0);
        for (int i = 0; i < 6; ++i)
            tickFlush(5.0);
        check(vault_log_count("vault.quick act=capture ok=0 why=parse") == 3 && s2m_vault::own_quick_for_load(got) &&
                  got == wantA,
              "quick-capture: an unreadable save is tried three times and the previous quickslots stay");

        Sleep(20);
        putSavFile("c.sav", "QUICK|SidA|SidB|SidC|SidD", 0);
        tickFlush(5.0);
        const std::array<std::string, 4> wantC = {"SidA", "SidB", "SidC", "SidD"};
        check(s2m_vault::own_quick_for_load(got) && got == wantC,
              "quick-capture: a newer save replaces the quickslots");
        G.peers[0].id = "peerB";
        check(!s2m_vault::own_quick_for_load(got),
              "quick-serve: what this client read belongs to the host session it was read in");
        G.peers[0].id = "peerA";

        // 11. Profile classes are stored when their hash changes and never from a host copy.
        G.flagsI["vaultmodsub"] = 1;
        const std::string clsP = "/Game/Mods/Profiled.Profiled_C";
        const std::string clsW = "/Game/Mods/Plain.Plain_C";
        G.profileClasses = {clsP};
        auto b64of = [](const std::string &raw) {
            return x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(raw.data()), raw.size());
        };
        auto idOf = [&](const std::string &cls, const std::string &raw) {
            s2x_modsub::Entry e;
            e.class_path = cls;
            e.fmt = "bin";
            e.b64_data = b64of(raw);
            return s2x_modsub::entry_blob_id(e).hash;
        };
        const std::string rawP1 = "profile-one-bytes", rawP2 = "profile-two-bytes!", rawPH = "profile-host-bytes";
        const std::string rawW1 = "world-one-bytes", rawWH = "host-own-copy-bytes";
        const std::string clsX = "/Game/Mods/Filler.Filler_C";
        auto setLive = [&](std::vector<std::pair<std::string, std::string>> cls) {
            G.mockModSubCapture.clear();
            for (const auto &c : cls)
                G.mockModSubCapture.push_back({c.first, "bin", b64of(c.second)});
        };
        vault_clear_logs();
        setLive({{clsP, rawP1}, {clsW, rawW1}, {clsX, "filler-1"}});
        G.hostKnown.clear();
        tickFlush(31.0);
        check(G.profileStores == 0 && vault_log_has("vault.profile act=wait cls=" + clsP),
              "profile-store: nothing is stored while the host's hashes for the class are not known");
        G.hostKnown = {clsP};
        tickFlush(31.0);
        check(G.profileStores == 1 && G.profiles[ckeyC + "|" + clsP] == rawP1 &&
                  !G.profiles.count(ckeyC + "|" + clsW) && vault_log_has("vault.profile act=store cls=" + clsP),
              "profile-store: a profile class is handed to the profile store, a plain one is not");
        tickFlush(31.0);
        check(G.profileStores == 1, "profile-store: an unchanged capture stores nothing again");
        setLive({{clsP, rawP2}, {clsW, rawW1}, {clsX, "filler-1"}});
        tickFlush(31.0);
        check(G.profileStores == 2 && G.profiles[ckeyC + "|" + clsP] == rawP2,
              "profile-store: a changed profile blob is stored again");
        const Vs v2 = drainVs();
        check(v2.haveMods && v2.mods.find(b64of(rawW1)) != std::string::npos &&
                  v2.mods.find(b64of(rawP2)) != std::string::npos,
              "profile-store: the upload still carries every class");

        // 12. A capture equal to the host's own copy is not uploaded; the previous blob of the class is.
        vault_clear_logs();
        G.hostCopyHashes[clsW] = idOf(clsW, rawWH);
        G.hostCopyHashes[clsP] = idOf(clsP, rawPH);
        G.gameLoaded[clsW] = idOf(clsW, rawWH); // both were put there by the game's own load
        G.gameLoaded[clsP] = idOf(clsP, rawPH);
        setLive({{clsP, rawPH}, {clsW, rawWH}, {clsX, "filler-2"}});
        tickFlush(31.0);
        const Vs v3 = drainVs();
        check(v3.haveMods && v3.mods.find(b64of(rawW1)) != std::string::npos &&
                  v3.mods.find(b64of(rawP2)) != std::string::npos && v3.mods.find(b64of(rawWH)) == std::string::npos &&
                  v3.mods.find(b64of(rawPH)) == std::string::npos &&
                  v3.mods.find(b64of("filler-2")) != std::string::npos &&
                  vault_log_has("vault.mod_upload act=refuse_host_copy cls=" + clsW) &&
                  vault_log_has("vault.mod_upload act=refuse_host_copy cls=" + clsP) && vault_log_has("kept=1"),
              "host-copy: a blob equal to the host's copy is replaced by the class's previous blob in the upload");
        check(G.profileStores == 2 && G.profiles[ckeyC + "|" + clsP] == rawP2,
              "host-copy: a refused profile blob does not replace the stored profile");

        // A class with nothing sent before is left out instead.
        vault_clear_logs();
        const std::string clsN = "/Game/Mods/Fresh.Fresh_C";
        G.hostCopyHashes[clsN] = idOf(clsN, rawWH);
        G.gameLoaded[clsN] = idOf(clsN, rawWH);
        setLive({{clsP, rawP2}, {clsW, rawW1}, {clsN, rawWH}, {clsX, "filler-3"}});
        tickFlush(31.0);
        const Vs v4 = drainVs();
        check(v4.haveMods && v4.mods.find(clsN) == std::string::npos && v4.mods.find(clsW) != std::string::npos &&
                  vault_log_has("vault.mod_upload act=refuse_host_copy cls=" + clsN) && vault_log_has("kept=0"),
              "host-copy: a host copy of a class this client never uploaded leaves that class out");

        // A blob equal to a host hash that the player's own edit produced (the game's load did not) goes up; it still
        // never reaches the profile.
        vault_clear_logs();
        G.gameLoaded.clear();
        const std::string clsE = "/Game/Mods/Own.Own_C";
        G.hostCopyHashes[clsE] = idOf(clsE, rawWH);
        setLive({{clsP, rawPH}, {clsE, rawWH}, {clsX, "filler-3b"}});
        tickFlush(31.0);
        const Vs v4b = drainVs();
        check(!vault_log_has("refuse_host_copy") && v4b.haveMods && v4b.mods.find(b64of(rawWH)) != std::string::npos &&
                  v4b.mods.find(b64of(rawPH)) != std::string::npos,
              "host-copy: a blob equal to a host hash that the player's own edit made is uploaded");
        check(G.profileStores == 3 && G.profiles[ckeyC + "|" + clsP] == rawPH,
              "profile-store: the player's own edit that equals a host hash is stored as the profile");

        // The record already had this exact blob: it goes up.
        vault_clear_logs();
        G.gameLoaded[clsW] = idOf(clsW, rawW1);
        G.hostCopyHashes.clear();
        G.hostCopyHashes[clsW] = idOf(clsW, rawW1);
        setLive({{clsP, rawP2}, {clsW, rawW1}, {clsX, "filler-4"}});
        tickFlush(31.0);
        const Vs v5 = drainVs();
        check(!vault_log_has("refuse_host_copy") && v5.haveMods && v5.mods.find(b64of(rawW1)) != std::string::npos,
              "host-copy: a blob the previous upload already carried is not refused when it equals the host's");
        G.hostCopyHashes.clear();

        // 13. A restore seeds the profile classes the record lacks, and only those.
        auto restoreWith = [&](const std::string &payload) {
            G.mockPawnReady = false;
            s2m_vault::client_on_host_save_loaded("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 0, 1);
            G.mockPawnReady = true;
            G.nowS += 1.0;
            G.vaultTick();
            G.nowS += 1.0;
            G.vaultTick();
            const std::string req = G.vbProducer();
            const size_t a = req.find('|');
            const size_t b = a == std::string::npos ? a : req.find('|', a + 1);
            const std::string seq =
                (a != std::string::npos && b != std::string::npos) ? req.substr(a + 1, b - a - 1) : "";
            G.lastRestored.clear();
            G.vaConsumer("R|" + seq + "|latest|exact|0/1|" + payload, sn);
        };
        const int storesBeforeSeed = G.profileStores;
        const std::string seeded = "seeded-profile-bytes";
        G.profiles[ckeyC + "|" + clsP] = seeded;
        vault_clear_logs();
        setLive({{clsP, rawW1}, {clsW, rawW1}}); // the live state is the host's copy
        restoreWith("V1|500|100;I|4|Bandage");
        check(G.lastRestored.size() == 1 && G.lastRestored[0].class_path == clsP &&
                  G.lastRestored[0].b64_data == b64of(seeded) && vault_log_has("vault.profile act=seed cls=" + clsP),
              "profile-seed: a record without the profile class gets this player's profile, nothing else is added");
        check(G.profileStores == storesBeforeSeed, "profile-seed: seeding does not write the profile back");

        vault_clear_logs();
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsP + "|bin|" + b64of("record-own-bytes"));
        check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of(seeded) &&
                  vault_log_has("vault.profile act=seed cls=" + clsP) && vault_log_has("replaced=1"),
              "profile-seed: the profile file wins over the blob a record holds for the class");

        // A record that holds the host's copy: the profile replaces it; with no profile the class is left out.
        vault_clear_logs();
        G.hostCopyHashes[clsP] = idOf(clsP, rawPH);
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsP + "|bin|" + b64of(rawPH));
        check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of(seeded) &&
                  vault_log_has("vault.profile act=skip_host_copy cls=" + clsP),
              "profile-seed: a record blob equal to a host hash is replaced by the profile");
        vault_clear_logs();
        const std::string keptProfile = G.profiles[ckeyC + "|" + clsP];
        G.profiles.erase(ckeyC + "|" + clsP);
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsP + "|bin|" + b64of(rawPH));
        check(G.lastRestored.empty() && vault_log_has("vault.profile act=skip_host_copy cls=" + clsP),
              "profile-seed: with no profile a host copy in the record is not restored");
        vault_clear_logs();
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsP + "|bin|" + b64of("record-own-bytes"));
        check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of("record-own-bytes") &&
                  !vault_log_has("vault.profile act=skip_host_copy"),
              "profile-seed: with no profile a record's own blob is restored as before");
        G.hostCopyHashes.clear();
        G.profiles[ckeyC + "|" + clsP] = keptProfile;

        // The player's own edit that equals a host hash was stored (above); the next restore puts it back over the
        // record's blob.
        G.profiles[ckeyC + "|" + clsP] = rawPH;
        G.hostCopyHashes[clsP] = idOf(clsP, rawPH);
        vault_clear_logs();
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsP + "|bin|" + b64of(rawP2));
        check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of(rawPH),
              "profile-seed: a stored own edit that equals a host hash wins on the next restore");
        G.hostCopyHashes.clear();
        G.profiles[ckeyC + "|" + clsP] = keptProfile;

        // An older host never sends hashes: the profile may be frozen, so a record that has the class keeps its
        // blob, and the profile only fills a class the record lacks.
        G.hostKnown.erase(clsP);
        vault_clear_logs();
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsP + "|bin|" + b64of("record-newer-bytes"));
        check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of("record-newer-bytes") &&
                  !vault_log_has("vault.profile act=seed"),
              "profile-seed: with the host's hashes unknown a record's blob is kept over the profile");
        vault_clear_logs();
        restoreWith("V1|500|100;I|4|Bandage");
        check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of(keptProfile) &&
                  vault_log_has("vault.profile act=seed cls=" + clsP),
              "profile-seed: with the host's hashes unknown the profile still fills a class the record lacks");
        G.hostKnown.insert(clsP);

        // A blob the game's own load put there, equal to a host hash, that the record already held: it uploads, and
        // it never reaches the profile.
        const std::string clsQ = "/Game/Mods/Profiled2.Profiled2_C";
        G.profileClasses.insert(clsQ);
        G.profiles.erase(ckeyC + "|" + clsQ);
        G.hostKnown.erase(clsQ); // restore while the class's hashes are unknown: the record's blob is restored
        setLive({{clsP, G.profiles[ckeyC + "|" + clsP]}, {clsQ, "q-host-bytes"}});
        restoreWith("V1|500|100;I|4|Bandage;M|" + clsQ + "|bin|" + b64of("q-host-bytes"));
        G.hostKnown.insert(clsQ);
        G.hostCopyHashes[clsQ] = idOf(clsQ, "q-host-bytes");
        G.gameLoaded[clsQ] = idOf(clsQ, "q-host-bytes");
        const int storesBeforeQ = G.profileStores;
        vault_clear_logs();
        tickFlush(31.0);
        check(
            G.profileStores == storesBeforeQ && !G.profiles.count(ckeyC + "|" + clsQ) &&
                !vault_log_has("refuse_host_copy cls=" + clsQ),
            "profile-store: a game-loaded host copy the record already held uploads but is not stored as the profile");
        G.hostCopyHashes.clear();
        G.gameLoaded.clear();

        vault_clear_logs();
        G.profiles.erase(ckeyC + "|" + clsP);
        restoreWith("V1|500|100;I|4|Bandage");
        check(G.lastRestored.empty() && !vault_log_has("vault.profile act=seed"),
              "profile-seed: without a stored profile nothing is seeded");

        // 13b. The profile is kept under the platform account: Steam, else EOS, else the install key. The install
        // key's profile is copied to the account key class by class, once, and kept.
        {
            const std::string eosId = "0123456789abcdef0123456789abcdef";
            const std::string steamStr = "76561198012345678";
            auto newSession = [&] {
                G.roleCb("host", "client");
                vault_clear_logs();
            };
            auto storeUnder = [&](const std::string &raw) {
                setLive({{clsP, raw}});
                tickFlush(31.0);
            };
            G.profiles.clear();
            G.steamId = 0;
            G.eosPuid.clear();
            newSession();
            storeUnder("by-install");
            check(G.profiles.count(ckeyC + "|" + clsP) == 1 && G.profiles[ckeyC + "|" + clsP] == "by-install" &&
                      vault_log_has("vault.profile act=owner kind=install key=" + ckeyC.substr(0, 6)) &&
                      vault_log_has("why=no_platform"),
                  "profile-owner: with no platform up the install key owns the profile, and the log says so");

            G.eosPuid = "bad puid!";
            newSession();
            storeUnder("by-install-2");
            check(G.profiles[ckeyC + "|" + clsP] == "by-install-2" && G.profiles.size() == 1,
                  "profile-owner: an EOS id that is not a valid key is not used");

            G.eosPuid = eosId;
            newSession();
            storeUnder("by-eos");
            check(G.profiles[eosId + "|" + clsP] == "by-eos" && G.profiles[ckeyC + "|" + clsP] == "by-install-2" &&
                      vault_log_has("vault.profile act=owner kind=eos key=012345..."),
                  "profile-owner: without Steam the EOS product user id owns the profile");

            // Steam wins over EOS. The account has no profile yet: the install key's is copied on first use.
            G.steamId = std::stoull(steamStr);
            G.profiles.erase(eosId + "|" + clsP);
            G.profiles[ckeyC + "|" + clsP] = "install-profile";
            newSession();
            restoreWith("V1|500|100;I|4|Bandage");
            check(
                vault_log_has("vault.profile act=owner kind=steam key=765611...") &&
                    G.profiles[steamStr + "|" + clsP] == "install-profile" &&
                    G.profiles[ckeyC + "|" + clsP] == "install-profile" && G.lastRestored.size() == 1 &&
                    G.lastRestored[0].b64_data == b64of("install-profile") &&
                    vault_log_has("vault.profile act=migrate cls=" + clsP),
                "profile-owner: Steam wins, and the install key's profile is copied to the account, the old one kept");

            // Once the account has the class the install key is never consulted again.
            G.profiles[steamStr + "|" + clsP] = "account-profile";
            G.profiles[ckeyC + "|" + clsP] = "stale-install-profile";
            newSession();
            restoreWith("V1|500|100;I|4|Bandage");
            check(G.lastRestored.size() == 1 && G.lastRestored[0].b64_data == b64of("account-profile") &&
                      !vault_log_has("vault.profile act=migrate") &&
                      G.profiles[steamStr + "|" + clsP] == "account-profile",
                  "profile-owner: an account that has the class keeps it, the install key does not override it");

            // A platform that comes up mid-session takes over from the next call.
            G.steamId = 0;
            G.eosPuid.clear();
            newSession();
            storeUnder("early");
            G.steamId = std::stoull(steamStr);
            vault_clear_logs();
            storeUnder("late");
            check(G.profiles[ckeyC + "|" + clsP] == "early" && G.profiles[steamStr + "|" + clsP] == "late" &&
                      vault_log_has("vault.profile act=owner kind=steam"),
                  "profile-owner: a platform that comes up later takes over, and the changed owner is stored to");
            G.steamId = 0;
            G.profiles.clear();
        }
        G.flagsI["vaultmodsub"] = 0;
        G.mockModSubCapture.clear();

        // 14. The record the host built (world package) serves the quickslots when this session has none of its own.
        G.mockPawnReady = false;
        G.mockEqIds.clear();
        G.mockPawnItems.clear();
        const std::string invPkt = v1.invPkt;
        check(!invPkt.empty(), "quick-serve: setup holds a client #VS record with quickslots");
        G.isHost = true;
        G.isClient = false;
        G.saveFolder = L"SaveGamesNOLA\\Host";
        G.roleCb("client", "host");
        s2m_vault::host_set_timeline("campQ", 0, false); // no quest events yet: the package needs none
        G.vsConsumer(invPkt, sn, 0);
        const std::string hGuid = "ABCDEF1234567890ABCDEF1234567890";
        raw_write_atomic(rq / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "Data" / (hGuid + ".sav"), "SAVEDATA");
        std::vector<uint8_t> rawWorld(64 * 1024);
        uint32_t rs = 777u;
        for (auto &bt : rawWorld)
        {
            rs = rs * 1664525u + 1013904223u;
            bt = static_cast<uint8_t>(rs >> 24);
        }
        s2m_vault::host_on_enqueue_save(hGuid, rawWorld.data(), rawWorld.size());
        s2m_vault::vault_flush_sync();
        std::string pkg;
        bool built = false;
        for (int ms = 0; ms < 1000; ms += 5)
        {
            if (G.sxBuilder && G.sxBuilder("w", "", pkg))
            {
                built = true;
                break;
            }
            if (pkg != "WAIT")
                break;
            Sleep(5);
        }
        check(built && pkg.rfind("NOLA_CDC1", 0) == 0, "quick-serve: setup builds the host's world package");
        G.isHost = false;
        G.isClient = true;
        G.roleCb("host", "client");
        check(!s2m_vault::own_quick_for_load(got), "quick-serve: a new session starts with no quickslots to serve");
        std::string hg, cid, ap, rw, err;
        int hs = 0, kh = 0;
        bool hasPos = false;
        double hpos[3] = {};
        check(s2m_vault::client_take_raw_world(pkg, hg, cid, hs, kh, ap, hasPos, hpos, rw, err),
              "quick-serve: setup takes the world package");
        vault_clear_logs();
        check(s2m_vault::own_quick_for_load(got) && got == wantA && vault_log_has("vault.quick act=serve src=record"),
              "quick-serve: the record that came with the world package serves the quickslots");

        s2m_vault::vault_test_set_quick_reader(nullptr);
        G.saveFolder = L"SaveGamesNOLA\\Host";
        G.oodleReady = false;
        G.peers[0].id.clear();
        G.isHost = true;
        G.isClient = false;
        G.roleCb("client", "host");
    }

    std::cout << (g_fails ? "FAIL" : "PASS") << " test_vault_timeline: " << g_fails << " failures\n";
    return g_fails ? 1 : 0;
}
