#include "s2m_vault.h"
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
#include <filesystem>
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

    std::mutex hookMu;
    std::condition_variable hookCv;
    std::function<void(const std::wstring &, std::string_view)> writeHook;

    std::vector<uint32_t> mockEqIds;
    std::vector<std::tuple<std::string, long long, uint32_t>> createdItems;
    std::unordered_set<std::string> failCreateSids;
    std::function<std::string()> vsProducer;
    std::function<void(std::string_view, const x0::Snap &, int)> vsConsumer;
    std::vector<s2x_modsub::Entry> mockModSubCapture;
    int modCaptureCalls = 0;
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
} G;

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
}
void on_tag_view(Mod, std::string_view tag, ConsumerV c)
{
    if (tag == "VB")
        G.vbConsumer = std::move(c);
    else if (tag == "VS")
        G.vsConsumer = std::move(c);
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
void io_urgent(const char *why)
{
    G.urgents.push_back(why ? why : "");
}
void screen_text_clear(std::string_view)
{
}
void ui_msg(std::string_view, std::string_view, double)
{
}
Ref first_of(const wchar_t *cls)
{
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
Call::Call(const Ref &, const wchar_t *)
{
}
Call::~Call()
{
}
Call &Call::i(const wchar_t *, int64_t)
{
    return *this;
}
Call &Call::f(const wchar_t *, float)
{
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
    return false;
}
float Call::rf(const wchar_t *) const
{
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
bool decSid(const std::string &s, IState &out)
{
    out = IState{};
    out.sid = s;
    return !out.sid.empty();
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
    return true;
}
bool remove(uintptr_t, uint32_t, long long, long long &)
{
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
void restore_all(const std::vector<Entry> &)
{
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
    return {};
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
            *out = L"SaveGamesNOLA\\Host";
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
    bool s2m_items_open_stash(uintptr_t *, uint64_t *)
    {
        return false;
    }
    bool s2m_items_refresh_widget(uint64_t)
    {
        return false;
    }
    int s2m_load_begins(char *guid33)
    {
        if (guid33)
            std::snprintf(guid33, 33, "none");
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
} // namespace

int main()
{
    const fs::path root = fs::temp_directory_path() / "nola_test_vault_timeline";
    std::error_code ec;
    fs::remove_all(root, ec);

    check(G.modInit != nullptr, "init: vault ModReg registered");
    G.modInit();
    check(G.vaProducer && G.vbConsumer && G.vaultTick, "init: VA/VB/vaultTick wired");

    // -------------------------------------------------------------------------
    // 1. Wave T4: mdir.empty() local writes + write-through RAM cache + gen race
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        std::atomic<bool> inWrite1{false};
        std::atomic<bool> releaseWrite1{false};
        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            G.writeHook = [&](const std::wstring &path, std::string_view) {
                if (path.find(L"gen_race.txt") != std::wstring::npos && !inWrite1.exchange(true))
                {
                    std::unique_lock<std::mutex> ul(G.hookMu);
                    G.hookCv.wait(ul, [&] { return releaseWrite1.load(); });
                }
            };
        }

        // Put stale bytes on disk first so we prove RAM cache serves new bytes before disk flush
        raw_write_atomic(root / "bridge" / "vault" / "gen_race.txt", "V1|1|100;I|1|StaleDisk");

        check(s2m_vault::vault_enqueue_write(L"vault\\gen_race.txt", "V1|100|100;I|1|Gen1"),
              "T4-1a: vault_enqueue_write succeeds with mdir.empty()");

        // Wait until worker enters writeHook for Gen1 (batch swapped, Gen1 inFlight)
        for (int i = 0; i < 200 && !inWrite1.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(inWrite1.load(), "T4-1b: worker started draining Gen1 with mdir.empty()");

        std::string got;
        check(s2m_vault::vault_read_cached(L"vault\\gen_race.txt", got) && got == "V1|100|100;I|1|Gen1",
              "T4-1c: vault_read_cached hits Gen1 in CM.inFlight before disk write completes");

        // Enqueue Gen2 while Gen1 is mid-write!
        check(s2m_vault::vault_enqueue_write(L"vault\\gen_race.txt", "V1|200|100;I|1|Gen2"),
              "T4-1d: vault_enqueue_write queues Gen2 concurrently while Gen1 in-flight");
        check(s2m_vault::vault_read_cached(L"vault\\gen_race.txt", got) && got == "V1|200|100;I|1|Gen2",
              "T4-1e: vault_read_cached returns Gen2 instead of Gen1");

        // Mirror-only op must NOT overwrite writeLocal or clear Gen2 payload
        s2m_vault::cloud_mirror_file_async(L"vault\\gen_race.txt");
        check(s2m_vault::vault_read_cached(L"vault\\gen_race.txt", got) && got == "V1|200|100;I|1|Gen2",
              "T4-1f: mirror-only cloud_mirror_file_async does not clear pending local payload");

        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            releaseWrite1.store(true);
        }
        G.hookCv.notify_all();
        s2m_vault::vault_flush_sync();

        std::string disk;
        check(raw_read_all(root / "bridge" / "vault" / "gen_race.txt", disk) && disk == "V1|200|100;I|1|Gen2",
              "T4-1g: Gen1 did not clobber Gen2 and Gen2 flushed cleanly to local disk with mdir.empty()");
        check(nola::threads::stats().vault_writes.load() >= 2 && nola::threads::stats().vault_mem_hits.load() >= 3 &&
                  nola::threads::stats().vault_hwm.load() >= 1 && nola::threads::stats().vault_q.load() == 0,
              "T4-1h: nola::threads::stats() vault counters recorded writes, mem hits, hwm, and drained queue");
    }

    // -------------------------------------------------------------------------
    // 2. Wave T4: Tombstone blocking & local prune with mdir.empty()
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        // Hold worker in writeHook on dummy file so we can observe pending tombstone blocking stale disk read
        std::atomic<bool> inHold{false};
        std::atomic<bool> releaseHold{false};
        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            G.writeHook = [&](const std::wstring &path, std::string_view) {
                if (path.find(L"hold_gate.txt") != std::wstring::npos && !inHold.exchange(true))
                {
                    std::unique_lock<std::mutex> ul(G.hookMu);
                    G.hookCv.wait(ul, [&] { return releaseHold.load(); });
                }
            };
        }
        raw_write_atomic(root / "bridge" / "vault" / "stale_tomb.txt", "V1|999|100;I|1|Stale");
        s2m_vault::vault_enqueue_write(L"vault\\hold_gate.txt", "V1|1|100");
        for (int i = 0; i < 200 && !inHold.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));

        // Create 85 old files + protected latest_ / meta_ / shared_stash files
        auto baseMt = fs::file_time_type::clock::now() - std::chrono::hours(2);
        for (int i = 0; i < 85; ++i)
        {
            fs::path p = root / "bridge" / "vault" / ("old" + std::to_string(i) + "_ck1.txt");
            raw_write_atomic(p, "V1|" + std::to_string(i) + "|100");
            fs::last_write_time(p, baseMt + std::chrono::seconds(i));
        }
        raw_write_atomic(root / "bridge" / "vault" / "latest_ck1.txt", "V1|500|100");
        raw_write_atomic(root / "bridge" / "vault" / "meta_ck1.txt", "T1|campA|10|20\n");
        raw_write_atomic(root / "bridge" / "vault" / "shared_stash.txt", "S1;1|Medkit");

        // Trigger local prune while worker is held
        s2m_vault::vault_enqueue_write(L"vault\\keep_me_ck1.txt", "V1|777|100", true);
        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            releaseHold.store(true);
        }
        G.hookCv.notify_all();
        s2m_vault::vault_flush_sync();

        check(!fs::exists(root / "bridge" / "vault" / "old0_ck1.txt") &&
                  !fs::exists(root / "bridge" / "vault" / "old24_ck1.txt") &&
                  fs::exists(root / "bridge" / "vault" / "old84_ck1.txt"),
              "T4-2a: local prune_vault_disk deletes oldest files beyond kMaxKeepFiles even when mdir.empty()");
        check(fs::exists(root / "bridge" / "vault" / "latest_ck1.txt") &&
                  fs::exists(root / "bridge" / "vault" / "meta_ck1.txt") &&
                  fs::exists(root / "bridge" / "vault" / "shared_stash.txt") &&
                  fs::exists(root / "bridge" / "vault" / "keep_me_ck1.txt"),
              "T4-2b: local prune preserves latest_*, meta_*, shared_stash, and active writes");

        // Also test cloud_enqueue_prune / remove tombstone directly via writeHook hold
        inHold.store(false);
        releaseHold.store(false);
        s2m_vault::vault_enqueue_write(L"vault\\hold_gate.txt", "V1|2|100");
        for (int i = 0; i < 200 && !inHold.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));

        // Queue delete via vault_read_cached check while pending/inFlight has remove=true
        // First verify stale_tomb.txt is readable before delete
        std::string tombOut;
        check(s2m_vault::vault_read_cached(L"vault\\stale_tomb.txt", tombOut) && tombOut == "V1|999|100;I|1|Stale",
              "T4-2c: stale_tomb.txt readable before prune tombstone");
        // Enqueue delete while worker is held -> tombstone in pending/inFlight must block reading stale disk bytes!
        check(s2m_vault::vault_enqueue_delete(L"vault\\stale_tomb.txt"),
              "T4-2d: vault_enqueue_delete queues remove=true tombstone");
        check(fs::exists(root / "bridge" / "vault" / "stale_tomb.txt") &&
                  !s2m_vault::vault_read_cached(L"vault\\stale_tomb.txt", tombOut),
              "T4-2e: remove=true tombstone blocks reading stale pre-delete bytes from disk");
        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            releaseHold.store(true);
        }
        G.hookCv.notify_all();
        s2m_vault::vault_flush_sync();
        check(!fs::exists(root / "bridge" / "vault" / "stale_tomb.txt") &&
                  !s2m_vault::vault_read_cached(L"vault\\stale_tomb.txt", tombOut),
              "T4-2f: stale_tomb.txt deleted from disk after flush and remains unreadable");
    }

    // -------------------------------------------------------------------------
    // 3. Wave T4: Tombstone blocking + cloud mirror write & prune when !mdir.empty()
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        G.saveApiDir = (root / "saved").string();
        fs::create_directories(root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta", ec);

        // Verify tombstone via MirrorQueue / inFlight: hold worker, queue write, then queue mirror+local prune
        s2m_vault::host_set_timeline("campA", 10, false);
        s2m_vault::host_save_payload(0, "h1000000000000000000000000000000", "ckm1", "V1|500|100;I|1|Ak74");
        s2m_vault::vault_flush_sync();

        const fs::path metaDir = root / "saved" / "STEAM" / "SaveGamesNOLA" / "Host" / "NolaMeta";
        check(fs::is_regular_file(metaDir / "vault_latest_ckm1.sav") &&
                  fs::is_regular_file(metaDir / "vault_meta_ckm1.sav") &&
                  fs::is_regular_file(metaDir / "vault_h1000000000000000000000000000000_ckm1.sav"),
              "T4-3a: cloud mirror receives latest, meta, and exact .sav files when mdir is set");

        // Test PendingOp remove tombstone blocking in vault_read_cached via s2m_vault::cloud::MirrorQueue semantics
        // Plus verify vault_read_cached blocks when stale file exists on disk while remove tombstone is queued!
        std::atomic<bool> inGate{false};
        std::atomic<bool> relGate{false};
        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            G.writeHook = [&](const std::wstring &p, std::string_view) {
                if (p.find(L"gate_tomb.txt") != std::wstring::npos && !inGate.exchange(true))
                {
                    std::unique_lock<std::mutex> ul(G.hookMu);
                    G.hookCv.wait(ul, [&] { return relGate.load(); });
                }
            };
        }
        auto oldMt = fs::file_time_type::clock::now() - std::chrono::hours(10);
        fs::path victim = root / "bridge" / "vault" / "0000_victim_ckm1.txt";
        raw_write_atomic(victim, "V1|123|100;I|1|OldVictim");
        fs::last_write_time(victim, oldMt);
        for (int i = 0; i < 82; ++i)
        {
            fs::path p = root / "bridge" / "vault" / ("save" + std::to_string(i) + "_ckm1.txt");
            raw_write_atomic(p, "V1|" + std::to_string(i) + "|100");
            fs::last_write_time(p, oldMt + std::chrono::seconds(i + 10));
        }

        // Wait inside writeHook while prune hasn't finished yet? Better: test direct tombstoned read by letting
        // prune run and verifying victim is gone, AND test write_text fails/succeeds cleanly
        s2m_vault::vault_enqueue_write(L"vault\\gate_tomb.txt", "V1|1|100", true);
        for (int i = 0; i < 200 && !inGate.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        {
            std::lock_guard<std::mutex> lk(G.hookMu);
            relGate.store(true);
        }
        G.hookCv.notify_all();
        s2m_vault::vault_flush_sync();
        check(!fs::exists(victim) && fs::is_regular_file(metaDir / "vault_meta_ckm1.sav"),
              "T4-3b: prune_vault_disk deletes victim and preserves vault_meta_*.sav in both local and mirror");
    }

    // -------------------------------------------------------------------------
    // 4. Item #12: Pre-client timeline gating, no-clobber, misclick recovery,
    //              diff_cid, legacy V1 compat, and hostLoadBusy/s2m_load_begins pause
    // -------------------------------------------------------------------------
    reset_env(root);
    {
        const std::string ckey = "thebean1234";
        const std::string h10 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        const std::string h5 = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
        const std::string h21 = "cccccccccccccccccccccccccccccccc";
        const std::string hCampB = "dddddddddddddddddddddddddddddddd";

        // 4A. First join at campA, kh=10
        s2m_vault::host_set_timeline("campA", 10, false);
        s2m_vault::host_on_load(h10);
        std::string out, src;
        check(!s2m_vault::host_load_payload(h10, ckey, out, src) && src.empty(),
              "12-4a: first join has no exact or latest save");

        // Protocol G -> E -> S (first_join_seed)
        send_vb("G|1|" + h10 + "|" + ckey);
        check(G.vaProducer(0).rfind("E|1|", 0) == 0, "12-4b: first join serves E|");
        send_vb("K|1|0");

        const std::string gear10 = "V1|500|100;I|2|Medkit";
        send_vb("S|2|" + h10 + "|" + ckey + "|0/1|" + gear10);
        check(s2m_vault::host_load_payload(h10, ckey, out, src) && src == "exact" && out == gear10,
              "12-4c: first_join_seed saves exact and latest (RAM cache hit)");

        // 4B. Forward progress to kh=20
        s2m_vault::host_set_timeline("campA", 20, false);
        const std::string gear20 = "V1|900|100;I|1|ExoSuit";
        send_vb("S|3|latest|" + ckey + "|0/1|" + gear20);
        check(s2m_vault::host_load_payload("latest", ckey, out, src) && src == "latest" && out == gear20,
              "12-4d: forward progress updates latest_<ckey> to ExoSuit");

        // 4C. Host misclicks and loads pre-client save h5 (campA, kh=5 < first_kh=10)
        s2m_vault::host_on_load(h5);
        s2m_vault::host_set_timeline("campA", 5, false);
        check(!s2m_vault::host_load_payload(h5, ckey, out, src) && src == "pre_client_clone",
              "12-4e: pre-client save h5 (kh=5 < first_kh=10) gates to pre_client_clone");

        send_vb("G|4|" + h5 + "|" + ckey);
        check(G.vaProducer(0).rfind("E|4|", 0) == 0, "12-4f: pre_client_clone serves E| over VA");
        send_vb("K|4|0");

        // Client spawns as Host clone and sends first_join_seed (h5) AND periodic ("latest") uploads
        const std::string oldBranchGear = "V1|100|100;I|1|PM";
        send_vb("S|5|" + h5 + "|" + ckey + "|0/1|" + oldBranchGear);
        send_vb("S|6|latest|" + ckey + "|0/1|" + oldBranchGear);

        // Verify latest_<ckey> was NOT clobbered and meta_<ckey> did NOT regress!
        s2m_vault::vault_flush_sync();
        std::string metaRaw, latestDisk;
        check(raw_read_all(root / "bridge" / "vault" / ("latest_" + ckey + ".txt"), latestDisk) && latestDisk == gear20,
              "12-4g: pre-client branch uploads NEVER overwrite latest_<ckey>.txt");
        check(raw_read_all(root / "bridge" / "vault" / ("meta_" + ckey + ".txt"), metaRaw) &&
                  metaRaw.find("T1|campA|10|20") == 0,
              "12-4h: pre-client branch uploads NEVER regress first_kh=10 or latest_kh=20");
        check(s2m_vault::host_load_payload(h5, ckey, out, src) && src == "exact" && out == oldBranchGear,
              "12-4i: per-hguid save h5_<ckey>.txt WAS saved for the older branch");

        // 4D. Reloading exact h5 at kh=5 restores exact, and periodic upload STILL does not clobber latest
        s2m_vault::host_on_load(h5);
        s2m_vault::host_set_timeline("campA", 5, false);
        send_vb("G|7|" + h5 + "|" + ckey);
        check(G.vaProducer(0).find("|exact|") != std::string::npos,
              "12-4j: reloading saved older-branch h5 restores src=exact");
        send_vb("K|7|0");
        send_vb("S|8|latest|" + ckey + "|0/1|V1|111|100;I|1|OldBranchPeriodic");
        s2m_vault::vault_flush_sync();
        check(raw_read_all(root / "bridge" / "vault" / ("latest_" + ckey + ".txt"), latestDisk) && latestDisk == gear20,
              "12-4k: periodic upload after exact restore on kh < first_kh STILL never overwrites latest");

        // 4E. Host recovers from misclick by loading newer save h21 (campA, kh=21 >= first_kh=10, no exact file)
        s2m_vault::host_on_load(h21);
        s2m_vault::host_set_timeline("campA", 21, false);
        check(s2m_vault::host_load_payload(h21, ckey, out, src) && src == "latest" && out == gear20,
              "12-4l: reloading newer save h21 (kh >= first_kh) restores Client's ExoSuit via latest");
        send_vb("G|9|" + h21 + "|" + ckey);
        check(G.vaProducer(0).find("|latest|0/1|" + gear20) != std::string::npos,
              "12-4m: VA serves R|...|latest|... with Client's ExoSuit after misclick recovery");
        send_vb("K|9|0");

        // 4F. Different campaign campB (even with kh=50 >= 10) gates to pre_client_clone and does not clobber campA
        s2m_vault::host_on_load(hCampB);
        s2m_vault::host_set_timeline("campB", 50, false);
        check(!s2m_vault::host_load_payload(hCampB, ckey, out, src) && src == "pre_client_clone",
              "12-4n: different campaign cid=campB gates to pre_client_clone even when kh >= first_kh");
        send_vb("G|10|" + hCampB + "|" + ckey);
        check(G.vaProducer(0).rfind("E|10|", 0) == 0, "12-4o: campB serves E|");
        send_vb("K|10|0");
        send_vb("S|11|latest|" + ckey + "|0/1|V1|222|100;I|1|CampBGear");
        s2m_vault::vault_flush_sync();
        check(raw_read_all(root / "bridge" / "vault" / ("latest_" + ckey + ".txt"), latestDisk) && latestDisk == gear20,
              "12-4p: campB uploads do not overwrite campA latest_<ckey>.txt");

        // 4G. Legacy V1|... file on disk without meta_<ckey>.txt still loads cleanly
        const std::string legKey = "legacythebean";
        raw_write_atomic(root / "bridge" / "vault" / ("latest_" + legKey + ".txt"), "V1|777|100;I|1|LegacyAk");
        s2m_vault::host_set_timeline("campA", 5, false);
        check(s2m_vault::host_load_payload("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", legKey, out, src) && src == "latest" &&
                  out == "V1|777|100;I|1|LegacyAk",
              "12-4q: legacy V1|... latest save without meta_<ckey>.txt still restores cleanly");

        // 4H. hostLoadBusy & s2m_load_begins delta pause periodic host_ask_view(vi, "latest")
        s2m_vault::host_on_load(h21);
        s2m_vault::host_set_timeline("campA", 21, false);
        G.nowS = 105.0; // past prior rx ackUntil (101.5)
        G.vaultTick();
        check(G.vaProducer(0).rfind("Q|", 0) == 0, "12-4r: baseline vaultTick emits initial periodic Q|...|latest");
        // Let askOn expire (>12s); periodicAt is 135.0
        G.nowS = 125.0;
        G.vaultTick();

        // Set hostLoadBusy=true and advance past periodicAt=135.0
        s2m_vault::host_set_timeline("campA", -1, true);
        G.nowS = 140.0;
        G.vaultTick();
        check(G.vaProducer(0).empty(), "12-4s: hostLoadBusy=true pauses periodic Q|...|latest");

        // Clear hostLoadBusy, then bump s2m_load_begins before next periodic tick
        s2m_vault::host_set_timeline("campA", 21, false);
        G.loadBeginsN = 5;
        G.nowS = 141.0;
        G.vaultTick();
        check(G.vaProducer(0).empty(), "12-4t: s2m_load_begins delta pauses periodic Q|...|latest");

        // Settle load -> periodic resumes
        s2m_vault::host_on_load(h21);
        G.nowS = 142.0;
        G.vaultTick();
        check(G.vaProducer(0).rfind("Q|", 0) == 0, "12-4u: periodic Q|...|latest resumes once host_on_load settles");

        // 4I. Round 9 #4 Option A: Unlimited forward progression + intermediate rollback leak guard + periodic save
        // guard
        const std::string h150 = "ffffffffffffffffffffffffffffffff";
        const std::string h250 = "11111111111111111111111111111111";
        const std::string h500 = "22222222222222222222222222222222";
        const std::string h999 = "33333333333333333333333333333333";

        // Forward jump well past prior kh=20 (kh=500, no exact save) restores latest and advances meta.latestKh=500
        s2m_vault::host_on_load(h500);
        s2m_vault::host_set_timeline("campA", 500, false);
        check(s2m_vault::host_load_payload(h500, ckey, out, src) && src == "latest" && out == gear20,
              "9D-#4a: unlimited forward progression kh=500 >= latest_kh=20 restores latest");
        const std::string gear500 = "V1|5000|100;I|1|GaussRifle";
        send_vb("S|12|latest|" + ckey + "|0/1|" + gear500);
        s2m_vault::vault_flush_sync();
        check(raw_read_all(root / "bridge" / "vault" / ("meta_" + ckey + ".txt"), metaRaw) &&
                  metaRaw.find("T1|campA|10|500") == 0,
              "9D-#4b: forward progression advances meta.latest_kh to 500");

        // Even higher forward kh=999 with no exact save still restores kh=500 latest
        s2m_vault::host_on_load(h999);
        s2m_vault::host_set_timeline("campA", 999, false);
        check(s2m_vault::host_load_payload(h999, ckey, out, src) && src == "latest" && out == gear500,
              "9D-#4c: unlimited forward progression kh=999 restores kh=500 GaussRifle");

        // Intermediate rollback: first_kh=10 <= kh=250 < latest_kh=500 (no exact save) gates to pre_client_clone
        s2m_vault::host_on_load(h250);
        s2m_vault::host_set_timeline("campA", 250, false);
        check(!s2m_vault::host_load_payload(h250, ckey, out, src) && src == "pre_client_clone",
              "9D-#4d: intermediate rollback kh=250 (first_kh=10 <= 250 < latest_kh=500) blocks future-gear leak");
        send_vb("G|13|" + h250 + "|" + ckey);
        check(G.vaProducer(0).rfind("E|13|", 0) == 0, "9D-#4e: intermediate rollback serves E| over VA");
        send_vb("K|13|0");
        send_vb("S|14|latest|" + ckey + "|0/1|V1|250|100;I|1|RollbackJunk");
        s2m_vault::vault_flush_sync();
        check(raw_read_all(root / "bridge" / "vault" / ("latest_" + ckey + ".txt"), latestDisk) &&
                  latestDisk == gear500,
              "9D-#4f: intermediate rollback periodic upload does NOT overwrite latest_<ckey>.txt");

        // Intermediate save WITH exact save (h150, kh=150): restores exact, but periodic upload still cannot overwrite
        // latest
        const std::string gear150 = "V1|1500|100;I|1|Vintar";
        raw_write_atomic(root / "bridge" / "vault" / (h150 + "_" + ckey + ".txt"), gear150);
        s2m_vault::host_on_load(h150);
        s2m_vault::host_set_timeline("campA", 150, false);
        check(s2m_vault::host_load_payload(h150, ckey, out, src) && src == "exact" && out == gear150,
              "9D-#4g: intermediate save h150 with exact file still restores exact gear");
        send_vb("G|15|" + h150 + "|" + ckey);
        check(G.vaProducer(0).find("|exact|0/1|" + gear150) != std::string::npos,
              "9D-#4h: VA serves exact gear for intermediate save h150");
        send_vb("K|15|0");
        send_vb("S|16|latest|" + ckey + "|0/1|V1|155|100;I|1|IntermediatePeriodic");
        s2m_vault::vault_flush_sync();
        check(raw_read_all(root / "bridge" / "vault" / ("latest_" + ckey + ".txt"), latestDisk) &&
                  latestDisk == gear500,
              "9D-#4i: periodic upload after exact restore at kh=150 < latest_kh=500 STILL never overwrites latest");
        check(raw_read_all(root / "bridge" / "vault" / ("meta_" + ckey + ".txt"), metaRaw) &&
                  metaRaw.find("T1|campA|10|500") == 0,
              "9D-#4j: meta_<ckey>.txt stays T1|campA|10|500 after intermediate branch periodic upload");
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
        // Client sends SP (stash pull) while hv.askOn is true -> Q| blocks SE until N|<seq> arrives.
        send_vb("SP|77|0");
        check(G.vaProducer(0).rfind("Q|", 0) == 0, "10E-#3b: hv.askOn blocks SE while pending");
        // Host receives #VB:N|<seq> -> clears hv.askOn immediately so #VA emits SE|77|0 on the very next poll!
        send_vb("N|" + std::to_string(qSeq));
        check(G.vaProducer(0) == "SE|77|0", "10E-#3c: #VB:N|<seq> clears hv.askOn immediately and unblocks stash SE");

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
        // Round 11.1 task 2: after the legacy G|->R| restore the Client must push inventory so Host.shadow is filled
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

        // Round 11.1 E2E: host_build_sx_pkg -> client_take_raw_world. ap must carry every quest_log event (cli_n == kh)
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

    // Round 11.1: modsub capture is cached (30 s) not per host_tick; binary blob keeps a 155 KB entry; cap log once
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
        G.playerKv[1] = std::string("NKV\x01", 4) + "P_HOST_B";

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
        peerSync(hPastMeta, ckey); // the peer confirms it is on the Host's current save (lifts the load fence)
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
        check(s2m_vault::host_load_payload(hAhead, ckeyFwd, out, src) && src == "exact" && out == gear,
              "forward save/load at kh=2500 persists and restores the client vault exactly");

        // ---------------------------------------------------------------------
        // The two contamination windows a rollback opens. A stale #VS I| (Client still on kh=3302) must
        // never be merged — neither while the Host timeline is unsettled nor after the rollback timeline is set
        // but before the Client has loaded that save — and the stream must resume once the peer confirms H.curGuid.
        // ---------------------------------------------------------------------
        const std::string hRoll = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";   // kh=1996 rollback target, no .nola_meta
        const std::string hNewer = "ffffffffffffffffffffffffffffffff";  // kh=1500 rollback target, no .nola_meta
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

    // Audit 3 #8: !CM.accepting fallback write/delete safely updates disk and clears queue state
    {
        const std::wstring postRel = L"vault\\post_shutdown_test.txt";
        check(s2m_vault::vault_enqueue_write(postRel, "POST_SHUTDOWN_BYTES"),
              "A3-#8a: post-shutdown vault_enqueue_write succeeds directly");
        std::string readBack;
        check(s2m_vault::vault_read_cached(postRel, readBack) && readBack == "POST_SHUTDOWN_BYTES",
              "A3-#8b: post-shutdown write is readable on disk");
        check(s2m_vault::vault_enqueue_delete(postRel),
              "A3-#8c: post-shutdown vault_enqueue_delete deletes file directly");
        check(!s2m_vault::vault_read_cached(postRel, readBack), "A3-#8d: post-shutdown deleted file is unreadable");
    }

    std::cout << (g_fails ? "FAIL" : "PASS") << " test_vault_timeline: " << g_fails << " failures\n";
    return g_fails ? 1 : 0;
}
