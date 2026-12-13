#include "../common/x0_stub.h"
#include "nola_mod_api.h"
#include "s2x_hot_reg.h"
#include "s2x_modbus.h"
#include "s2x_modsub.h"
#include "s2x_modsub_profile.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace
{
struct DispatchedEv
{
    int sender_pid = 0;
    std::string mod_id;
    std::string key;
    std::string payload;
};

std::vector<DispatchedEv> g_dispatched;
std::map<std::string, x0::Producer> g_ownTags;
std::map<std::string, x0::ConsumerV> g_tagViewCbs;
bool g_coop = true;
int g_myPid = 0;
std::map<int, int> g_viewPids;
} // namespace

namespace x0
{
bool coop()
{
    return g_coop;
}
int my_pid()
{
    return is_host() ? 0 : g_myPid;
}
int view_pid(int view)
{
    if (is_host())
        return view + 1;
    auto it = g_viewPids.find(view);
    return it != g_viewPids.end() ? it->second : (view == 0 ? 0 : -1);
}
bool own_tag(Mod, std::string_view tag, Producer p)
{
    g_ownTags[std::string(tag)] = std::move(p);
    return true;
}
void on_tag_view(Mod, std::string_view tag, ConsumerV c)
{
    g_tagViewCbs[std::string(tag)] = std::move(c);
}
} // namespace x0

namespace x0::modsub
{
void dispatch_mod_event(int sender_pid, std::string_view mod_id, std::string_view key, std::string_view payload)
{
    g_dispatched.push_back({sender_pid, std::string(mod_id), std::string(key), std::string(payload)});
}
} // namespace x0::modsub

static int g_pass = 0;
static int g_fail = 0;

static void check(bool ok, const char *name)
{
    if (ok)
    {
        ++g_pass;
    }
    else
    {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", name);
    }
}

int main()
{
    x0_stub::state().reset();
    x0_stub::state().role = "host";
    x0_stub::state().now_s = 10.0;
    s2x_modbus::init();

    // 1. NolaKv 4-byte sentinel & tombstone round-trip
    {
        std::string emptyW = s2x_modbus::export_world_kv();
        check(emptyW.size() == s2x_modbus::kKvSentinelLen && s2x_modbus::is_kv_populated(emptyW),
              "empty world_kv exports 4-byte sentinel");
        std::string emptyP = s2x_modbus::export_player_kv(0);
        check(emptyP.size() == s2x_modbus::kKvSentinelLen && s2x_modbus::is_kv_populated(emptyP),
              "empty player_kv exports 4-byte sentinel");

        check(s2x_modbus::set_world_state("Mod.A-1", "k1", "v1"), "host set_world_state ok");
        check(s2x_modbus::set_player_state("Mod.A-1", "pk1", "pv1"), "set_player_state ok");
        std::string blobW = s2x_modbus::export_world_kv();
        std::string blobP = s2x_modbus::export_player_kv(0);
        check(blobW.size() > s2x_modbus::kKvSentinelLen, "non-empty world_kv exports >4B");
        check(blobP.size() > s2x_modbus::kKvSentinelLen, "non-empty player_kv exports >4B");

        // Corrupt import fails without clobbering
        check(!s2x_modbus::import_world_kv("BAD!"), "corrupt world_kv rejected");
        std::string got;
        check(s2x_modbus::get_world_state("Mod.A-1", "k1", got) && got == "v1",
              "corrupt import preserves existing state");

        // Delete last key -> tombstone still exports 4-byte sentinel
        check(s2x_modbus::set_player_state("Mod.A-1", "pk1", ""), "delete player key via empty string");
        check(!s2x_modbus::get_player_state(0, "Mod.A-1", "pk1", got), "deleted key absent");
        std::string tombP = s2x_modbus::export_player_kv(0);
        check(tombP.size() == s2x_modbus::kKvSentinelLen && s2x_modbus::is_kv_populated(tombP),
              "deleted last key keeps 4-byte sentinel");

        // Clear & re-import world KV
        check(s2x_modbus::import_world_kv(""), "empty string clears world_kv");
        check(!s2x_modbus::get_world_state("Mod.A-1", "k1", got), "cleared world_kv empty");
        check(s2x_modbus::import_world_kv(blobW), "re-import world_kv ok");
        check(s2x_modbus::get_world_state("Mod.A-1", "k1", got) && got == "v1", "re-imported world_kv restored");
    }

    // 2. #XM wire framing, Base64URL anti-injection, sliding TX ring, RX dedupe, Host player RX cb
    {
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "host";
        x0_stub::state().now_s = 100.0;
        auto xmProd = g_ownTags["XM"];
        auto xmConsV = g_tagViewCbs["XM"];
        check(static_cast<bool>(xmProd) && static_cast<bool>(xmConsV), "XM producer & consumer registered");

        int cbView = -1, cbPid = -1;
        std::string cbBlob;
        s2x_modbus::on_host_rx_player_kv([&](int v, int pid, std::string_view blob) {
            cbView = v;
            cbPid = pid;
            cbBlob.assign(blob);
        });

        // Payload containing #VA: #XM: ; | and null bytes
        std::string nasty("#VA:inject;#XM:fake|pipe");
        nasty.push_back('\0');
        nasty.append("tail");
        check(s2x_modbus::emit_event("TestMod", "ev_1", nasty), "emit_event with #TAG; | NUL");
        check(s2x_modbus::set_player_state("TestMod", "st_1", "100"), "set_player_state in same ring");
        check(s2x_modbus::set_player_state("TestMod", "st_1", ""), "delete_player_state in same ring");

        // TX emits the same ring every tick while the whole ring fits one tick (no rotation), with zero # chars
        std::string tx1 = xmProd();
        std::string tx2 = xmProd();
        check(!tx1.empty() && tx1 == tx2 && tx1.find('#') == std::string::npos,
              "XM wire payload stable across ticks (ascending seq, zero # chars)");

        // TX holds sliding ring for 1.5s, expires after >1.5s
        x0_stub::state().now_s = 101.0;
        check(xmProd() == tx1, "XM sliding window retains entry within 1.5s");
        x0_stub::state().now_s = 101.6;
        check(xmProd().empty(), "XM sliding window expires entry after 1.5s");

        // RX from view 0 (sender_pid = 1 on host): E + accepted P both dispatch OnNolaModEvent; Client W rejected
        g_dispatched.clear();
        std::string b64Nasty = x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(nasty.data()), nasty.size());
        std::string rxWire = "E|7|TestMod|ev_1|" + b64Nasty + ";P|8|TestMod|hp|MTAw;W|9|TestMod|hacked|MQ";
        x0::Snap snap{};
        xmConsV(rxWire, snap, 0);

        check(g_dispatched.size() == 2 && g_dispatched[0].sender_pid == 1 && g_dispatched[0].mod_id == "TestMod" &&
                  g_dispatched[0].key == "ev_1" && g_dispatched[0].payload == nasty && g_dispatched[1].key == "hp" &&
                  g_dispatched[1].payload == "100",
              "RX dispatches ModEvent for E and accepted P with intact payload");
        std::string got;
        check(s2x_modbus::get_player_state(1, "TestMod", "hp", got) && got == "100",
              "RX updates remote player_kv for sender_pid=1");
        check(cbView == 0 && cbPid == 1 && s2x_modbus::is_kv_populated(cbBlob),
              "Host RX player_kv invokes on_host_rx_player_kv");
        check(!s2x_modbus::get_world_state("TestMod", "hacked", got), "Client W frame rejected by Host");

        // Dedupe same (sender_pid, seq)
        g_dispatched.clear();
        xmConsV(rxWire, snap, 0);
        check(g_dispatched.empty(), "RX dedupes repeated (sender_pid, seq)");

        // Client deleting its last player key fires Host callback with 4-byte sentinel & dispatches OnNolaModEvent
        cbBlob.clear();
        g_dispatched.clear();
        xmConsV("P|10|TestMod|hp|", snap, 0);
        check(!s2x_modbus::get_player_state(1, "TestMod", "hp", got), "RX tombstone deletes remote key");
        check(g_dispatched.size() == 1 && g_dispatched[0].key == "hp" && g_dispatched[0].payload.empty(),
              "RX tombstone dispatches OnNolaModEvent");
        check(cbBlob.size() == s2x_modbus::kKvSentinelLen && s2x_modbus::is_kv_populated(cbBlob),
              "RX tombstone notifies Host with 4-byte sentinel");

        // Out-of-order older seq=9 for same key 'hp' must NOT resurrect deleted key
        g_dispatched.clear();
        xmConsV("P|9|TestMod|hp|OTk", snap, 0);
        check(!s2x_modbus::get_player_state(1, "TestMod", "hp", got) && g_dispatched.empty(),
              "RX drops out-of-order older state seq after tombstone");

        // Client RX of Host W update also dispatches OnNolaModEvent
        x0_stub::state().role = "client";
        g_myPid = 1;
        g_dispatched.clear();
        xmConsV("W|5|TestMod|phase|Mg", snap, 0);
        check(s2x_modbus::get_world_state("TestMod", "phase", got) && got == "2" && g_dispatched.size() == 1 &&
                  g_dispatched[0].sender_pid == 0 && g_dispatched[0].key == "phase" && g_dispatched[0].payload == "2",
              "Client RX accepts Host W frame and dispatches OnNolaModEvent");
        x0_stub::state().role = "host";
        g_myPid = 0;
    }

    // 2b. A view-0 session reset clears the W:0 sequence entries, so a world value re-sent at a seq it already used
    // applies.
    {
        x0_stub::state().role = "client";
        g_myPid = 1;
        const auto xmConsV = g_tagViewCbs["XM"];
        x0::Snap snap{};
        std::string got;
        xmConsV("W|20|TestMod|lvl|MQ", snap, 0);
        xmConsV("W|20|TestMod|lvl|Mg", snap, 0);
        check(s2x_modbus::get_world_state("TestMod", "lvl", got) && got == "1",
              "client keeps the first world value for a repeated seq");
        x0_stub::fire_view_session(0, x0::Peer{});
        xmConsV("W|20|TestMod|lvl|Mg", snap, 0);
        check(s2x_modbus::get_world_state("TestMod", "lvl", got) && got == "2",
              "view-0 session reset clears the W:0 sequence dedupe");
        x0_stub::state().role = "host";
        g_myPid = 0;
    }

    // 3. Caps: ID regex, 256B raw cap, 4096 B/s token bucket (TX & RX), 64 keys, 16384 B, Client world-write block
    {
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "client";
        g_myPid = 1;
        x0_stub::state().now_s = 200.0;
        check(!s2x_modbus::set_world_state("ModA", "k", "v"), "Client set_world_state blocked");
        check(!s2x_modbus::emit_event("", "k", "v"), "empty mod_id rejected");
        check(!s2x_modbus::emit_event("Bad/Mod", "k", "v"), "slash in mod_id rejected");
        check(!s2x_modbus::emit_event(std::string(33, 'a'), "k", "v"), ">32 char mod_id rejected");
        check(!s2x_modbus::emit_event("ModA", "k", std::string(257, 'x')), ">256 B payload rejected");

        // TX token bucket: 16 * 256 = 4096 B ok, 17th rejected, refills after 1s
        const std::string p256(256, 'a');
        for (int i = 0; i < 16; ++i)
            check(s2x_modbus::emit_event("RateMod", "k", p256), "TX within 4096 B/s bucket");
        check(!s2x_modbus::emit_event("RateMod", "k", p256), "TX 17th 256B packet hits 4096 B/s cap");
        x0_stub::state().now_s = 200.5;
        for (int i = 0; i < 8; ++i)
            check(s2x_modbus::emit_event("RateMod", "k", p256), "TX refills 2048 B in 0.5s");
        check(!s2x_modbus::emit_event("RateMod", "k", p256), "TX exhausted after refill");

        // 64 keys cap
        for (int i = 0; i < 64; ++i)
            check(s2x_modbus::set_player_state("CapMod", "k" + std::to_string(i), "v"), "64 keys allowed");
        check(!s2x_modbus::set_player_state("CapMod", "k64", "v"), "65th key rejected");

        // 16384 B cap (using 256 B values: 64 * (4 + 256) = 16640 > 16384; advance clock to avoid TX bucket)
        for (int i = 0; i < 64; ++i)
        {
            if (i % 16 == 0)
                x0_stub::state().now_s += 1.0;
            const std::string key =
                "b" + std::to_string(i / 10) +
                std::to_string(i % 10); // 3 bytes + 256 = 259 B -> 63*259 = 16317 <= 16384, 64*259 = 16576 > 16384
            const bool ok = s2x_modbus::set_player_state("ByteMod", key, p256);
            if (i < 63)
                check(ok, "within 16384 B scope cap");
            else
                check(!ok, "exceeding 16384 B scope cap rejected");
        }

        // RX token bucket: 16 * 256 B from host ok, 17th dropped
        auto xmConsV = g_tagViewCbs["XM"];
        g_dispatched.clear();
        x0::Snap snap{};
        const std::string b256 = x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(p256.data()), p256.size());
        for (int i = 1; i <= 17; ++i)
            xmConsV("E|" + std::to_string(i) + "|RxRate|k|" + b256, snap, 0);
        check(g_dispatched.size() == 16, "RX enforces 4096 B/s token bucket");
    }

    // 4. NolaModApiV1 + NolaModApiHub callback survival across reload shutdown/init
    {
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "host";
        x0_stub::state().now_s = 300.0;
        const NolaModApiV1 *api = nola_get_mod_api_v1();
        check(api != nullptr && api->struct_size == sizeof(NolaModApiV1) && api->api_version == 1,
              "nola_get_mod_api_v1 valid");

        int hits = 0;
        std::string lastPayload;
        std::pair<int *, std::string *> ctx{&hits, &lastPayload};
        const uint64_t subAll = api->subscribe_events(
            nullptr,
            [](int, const char *, const char *, const char *payload, size_t len, void *u) {
                auto *c = static_cast<std::pair<int *, std::string *> *>(u);
                ++(*c->first);
                c->second->assign(payload, len);
            },
            &ctx);
        check(subAll != 0, "C API subscribe_events returns handle");

        check(api->set_world_state("ApiMod", "wk", "wv", 2) == 1, "C API set_world_state ok");
        char buf[32]{};
        size_t outLen = 0;
        check(api->get_world_state("ApiMod", "wk", buf, sizeof(buf), &outLen) == 1 && outLen == 2 &&
                  std::string(buf, outLen) == "wv",
              "C API get_world_state ok");

        // Simulate hot-reload shutdown -> null active_impl -> re-init -> C callbacks in hub survive!
        for (auto &fn : x0::hot::reg().downs)
            if (fn)
                fn();
        check(api->is_host() == 0, "NolaModApiHub returns 0 safely while active_impl is null");
        s2x_modbus::init();
        check(api->is_host() == 1, "NolaModApiHub restores active_impl on re-init");

        // Verify RX event callback still fires (and poll_events works)
        auto xmConsV = g_tagViewCbs["XM"];
        x0::Snap snap{};
        xmConsV("E|1|ApiMod|ping|aGk", snap, 0);
        check(hits == 1 && lastPayload == "hi", "C API callback survived shutdown & received event");
        auto polled = s2x_modbus::poll_events();
        check(polled.size() == 1 && polled[0].payload == "hi", "poll_events drained event");

        api->unsubscribe_events(subAll);
        xmConsV("E|2|ApiMod|ping|aGk", snap, 0);
        check(hits == 1, "unsubscribe_events stops delivery");
    }

    // 5. A view-session change re-admits the peer's seq 1 while its imported player KV survives
    {
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "host";
        x0_stub::state().now_s = 400.0;
        auto xmConsV = g_tagViewCbs["XM"];
        x0::Snap snap{};
        xmConsV("P|1|TestMod|hp|MTAw;P|2|TestMod|k2|MQ", snap, 0);
        std::string got;
        check(s2x_modbus::get_player_state(1, "TestMod", "hp", got) && got == "100", "view 0 P frame sets peer KV");

        x0_stub::fire_view_session(0, x0::Peer{});
        check(s2x_modbus::get_player_state(1, "TestMod", "k2", got) && got == "1",
              "view-session change keeps the peer's imported player KV");

        g_dispatched.clear();
        xmConsV("P|1|TestMod|hp|MjA", snap, 0);
        check(s2x_modbus::get_player_state(1, "TestMod", "hp", got) && got == "20" && g_dispatched.size() == 1,
              "view-session change re-admits seq 1 from the same peer");
    }

    // 6. TX ring bigger than one 750 B tick: every live entry gets airtime within a few ticks
    {
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "host";
        x0_stub::state().now_s = 450.0;
        auto xmProd = g_ownTags["XM"];
        const std::string p100(100, 'z');
        for (int i = 0; i < 8; ++i)
            check(s2x_modbus::emit_event("RotMod", "e" + std::to_string(i), p100), "RotMod event queued");

        std::map<uint64_t, int> seqHits;
        for (int tick = 0; tick < 4; ++tick)
        {
            const std::string wire = xmProd();
            check(!wire.empty() && wire.size() <= 750, "XM tick stays within 750 B");
            size_t pos = 0;
            while (pos < wire.size())
            {
                const size_t sc = wire.find(';', pos);
                const std::string rec = wire.substr(pos, sc == std::string::npos ? std::string::npos : sc - pos);
                const size_t b1 = rec.find('|');
                const size_t b2 = rec.find('|', b1 + 1);
                ++seqHits[std::stoull(rec.substr(b1 + 1, b2 - b1 - 1))];
                if (sc == std::string::npos)
                    break;
                pos = sc + 1;
            }
        }
        check(seqHits.size() == 8, "TX rotation delivers all 8 live entries within 4 ticks");
    }

    // 7. Host hashes: the host publishes its own blob hashes as `H` records, clients keep them, older peers ignore them
    {
        using x0::modsub::class_key;
        using x0::modsub::HostCmp;
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "host";
        x0_stub::state().now_s = 500.0;
        g_myPid = 0;
        auto xmProd = g_ownTags["XM"];
        const std::string kMcm = class_key("/Game/MCM/MWS_MCM_C");
        const std::string kPack = class_key("/Game/BP_BackpacksPackInit_C");
        check(kMcm.size() == 16 && kMcm != kPack && kMcm == class_key("/GAME/mcm/mws_mcm_c"),
              "class_key is 16 hex digits, per class, case-insensitive");

        check(s2x_modbus::publish_host_hash(kMcm, 0x1111), "host publishes a new class hash");
        check(!s2x_modbus::publish_host_hash(kMcm, 0x1111), "an unchanged hash is not re-queued");
        check(!s2x_modbus::publish_host_hash("short", 0x1111), "a key that is not a class key is refused");
        check(!s2x_modbus::publish_host_hash(kPack, 0), "a zero hash is refused");
        check(s2x_modbus::host_copy(kMcm, 0x1111) == HostCmp::same &&
                  s2x_modbus::host_copy(kMcm, 0x2222) == HostCmp::other &&
                  s2x_modbus::host_copy(kPack, 0x1111) == HostCmp::unknown,
              "host_copy on the host reads its own table");
        const std::string tx = xmProd();
        check(tx.rfind("H|", 0) == 0 && tx.find("|nola.hh|" + kMcm + "|") != std::string::npos &&
                  tx.find('#') == std::string::npos,
              "XM carries an H record for the class");

        // The host's newest hash changes: history keeps the earlier ones, newest first.
        check(s2x_modbus::publish_host_hash(kMcm, 0x2222), "a changed hash is queued");
        check(s2x_modbus::host_copy(kMcm, 0x1111) == HostCmp::same &&
                  s2x_modbus::host_copy(kMcm, 0x2222) == HostCmp::same,
              "the host's earlier hash still counts as a host copy");

        // A peer joins: everything is queued again after the earlier records expired.
        x0_stub::state().now_s = 510.0;
        check(xmProd().empty(), "expired H records leave the ring");
        x0_stub::fire_view_session(0, x0::Peer{});
        const std::string tx2 = xmProd();
        check(tx2.find("|nola.hh|" + kMcm + "|") != std::string::npos, "a joining peer gets the table again");
        x0_stub::state().now_s = 520.0;
        s2x_modbus::republish_host_hashes();
        check(xmProd().find("|nola.hh|" + kMcm + "|") != std::string::npos, "republish queues every held class");

        // Client side: take the host's record from the wire.
        std::string hostWire = tx2;
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "client";
        g_myPid = 1;
        x0_stub::state().now_s = 600.0;
        auto xmConsV = g_tagViewCbs["XM"];
        x0::Snap snap{};
        g_dispatched.clear();
        check(s2x_modbus::host_copy(kMcm, 0x2222) == HostCmp::unknown,
              "a client knows nothing before the host reports");
        xmConsV(hostWire, snap, 0);
        check(s2x_modbus::host_copy(kMcm, 0x2222) == HostCmp::same &&
                  s2x_modbus::host_copy(kMcm, 0x1111) == HostCmp::same &&
                  s2x_modbus::host_copy(kMcm, 0x3333) == HostCmp::other &&
                  s2x_modbus::host_copy(kPack, 0x2222) == HostCmp::unknown,
              "client holds the host's hashes per class");
        check(g_dispatched.empty() && s2x_modbus::poll_events().empty(), "H records never reach mods");

        // What a client must refuse.
        auto rec = [](const std::string &mod, const std::string &key, uint64_t seq, const std::string &val) {
            return "H|" + std::to_string(seq) + "|" + mod + "|" + key + "|" +
                   x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(val.data()), val.size());
        };
        const std::string one = x0::modsub::encode_host_hashes({0x4444});
        xmConsV(rec("nola.hh", kPack, 900, one), snap, 0);
        check(s2x_modbus::host_copy(kPack, 0x4444) == HostCmp::same, "a fresh class record is stored");
        xmConsV(rec("nola.hh", kPack, 800, x0::modsub::encode_host_hashes({0x5555})), snap, 0);
        check(s2x_modbus::host_copy(kPack, 0x5555) == HostCmp::other,
              "an older sequence does not replace a newer record");
        const std::string kOther = class_key("/Game/Other_C");
        xmConsV(rec("nola.hh", kOther, 901, std::string(7, 'x')), snap, 0);
        xmConsV(rec("nola.hh", kOther, 902, std::string(8, '\0')), snap, 0);
        xmConsV(rec("nola.hh", kOther, 903, std::string(40, 'x')), snap, 0);
        xmConsV(rec("other.mod", kOther, 904, one), snap, 0);
        xmConsV(rec("nola.hh", "toolong-key", 905, one), snap, 0);
        check(s2x_modbus::host_copy(kOther, 0x4444) == HostCmp::unknown,
              "malformed, zero, oversized and foreign-id records are dropped");
        g_viewPids[1] = 2;
        xmConsV(rec("nola.hh", kOther, 906, one), snap, 1);
        check(s2x_modbus::host_copy(kOther, 0x4444) == HostCmp::unknown, "an H record from another client is ignored");

        // A new host session forgets the old host's hashes.
        x0_stub::fire_view_session(0, x0::Peer{});
        check(s2x_modbus::host_copy(kPack, 0x4444) == HostCmp::unknown,
              "a view-0 session reset clears the host hashes");
        xmConsV(rec("nola.hh", kPack, 900, one), snap, 0);
        check(s2x_modbus::host_copy(kPack, 0x4444) == HostCmp::same, "the reset also clears the H sequence dedupe");

        // A host never takes H records from the wire.
        s2x_modbus::reset_session_for_test();
        x0_stub::state().role = "host";
        g_myPid = 0;
        xmConsV(rec("nola.hh", kPack, 1000, one), snap, 0);
        check(s2x_modbus::host_copy(kPack, 0x4444) == HostCmp::unknown, "the host ignores H records");

        // An older host's frame carries no H record: the table stays unknown, the other records still apply.
        x0_stub::state().role = "client";
        g_myPid = 1;
        xmConsV("W|2000|TestMod|lvl|MQ;E|2001|TestMod|ev|aGk", snap, 0);
        std::string got;
        check(s2x_modbus::host_copy(kPack, 0x4444) == HostCmp::unknown &&
                  s2x_modbus::get_world_state("TestMod", "lvl", got) && got == "1",
              "a frame without H records leaves the hashes unknown and the rest intact");
        x0_stub::state().role = "host";
        g_myPid = 0;
        g_viewPids.clear();
    }

    // 8. Host hash history, wire value codec
    {
        x0::modsub::HostHashes hh;
        for (uint64_t h = 1; h <= 6; ++h)
            check(hh.note("k", h), "each new hash is a change");
        check(!hh.note("k", 6), "the newest hash again is not a change");
        check(hh.compare("k", 6) == x0::modsub::HostCmp::same && hh.compare("k", 3) == x0::modsub::HostCmp::same &&
                  hh.compare("k", 2) == x0::modsub::HostCmp::other,
              "history keeps the newest kHostHashKeep hashes");
        check(hh.note("k", 4) && hh.all().at("k").front() == 4 && hh.all().at("k").size() == x0::modsub::kHostHashKeep,
              "an older hash coming back moves to the front without duplicating");
        std::vector<uint64_t> back;
        check(x0::modsub::decode_host_hashes(x0::modsub::encode_host_hashes(hh.all().at("k")), back) &&
                  back == hh.all().at("k"),
              "wire value round trips");
        check(!x0::modsub::decode_host_hashes("", back) && !x0::modsub::decode_host_hashes(std::string(9, 'a'), back) &&
                  !x0::modsub::decode_host_hashes(std::string(40, 'a'), back),
              "wire value rejects empty, ragged and oversized input");
    }

    // 9. Trace rate limit
    {
        x0::modsub::TraceGate g;
        check(!g.allow(10.0, "loaded|X").emit, "a closed gate emits nothing");
        g.open(100.0);
        int emitted = 0;
        for (int i = 0; i < 50; ++i)
            emitted += g.allow(100.0 + i * 0.01, "loaded|X").emit ? 1 : 0;
        check(emitted == x0::modsub::TraceGate::kBurst, "a burst of one key is capped at kBurst lines");
        check(g.allow(100.0 + 0.5, "requested|X").emit, "another key has its own burst");
        check(!g.allow(105.0, "loaded|X").emit, "no line within kGapS after the burst");
        const auto v = g.allow(100.0 + 0.5 + x0::modsub::TraceGate::kGapS + 1.0, "loaded|X");
        check(v.emit && v.skipped == 50 - x0::modsub::TraceGate::kBurst + 1,
              "the next line after kGapS reports how many were held back");
        check(!g.allow(100.0 + x0::modsub::TraceGate::kWindowS + 1.0, "loaded|X").emit,
              "nothing after the window closes");

        x0::modsub::TraceGate g2;
        g2.open(0.0);
        const x0::modsub::BlobId a{10, 0xAA}, b{11, 0xBB};
        check(g2.blob_changed("C", a) && !g2.blob_changed("C", a) && g2.blob_changed("C", b) && g2.blob_changed("D", a),
              "blob_changed reports only changes, per class");
        g2.open(0.0);
        check(g2.blob_changed("C", a), "opening a new window forgets the last blobs");
    }

    // 10. Leak watch: late host copy versus the player's own edit
    {
        using namespace x0::modsub;
        auto mk = [](const std::string &cls, const std::string &bytes) {
            return Entry{cls, "bin", b64url_encode(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size())};
        };
        auto hashOf = [&](const Entry &e) { return entry_blob_id(e).hash; };
        const std::string kCls = "/Game/MCM/MWS_MCM_C";
        const Entry own = mk(kCls, "own-settings");
        const Entry hostCopy = mk(kCls, std::string(500, 'H'));
        const Entry edited = mk(kCls, "own-settings-edited");
        uint64_t hostHash = hashOf(hostCopy);
        bool hostKnown = true;
        LeakWatch::HostFn host = [&](std::string_view, uint64_t h) {
            return !hostKnown ? HostCmp::unknown : h == hostHash ? HostCmp::same : HostCmp::other;
        };
        bool gameLoad = true; // whether the game's load event produced the live blob
        LeakWatch::GameFn game = [&](std::string_view, uint64_t) { return gameLoad; };
        auto lb = [&](const Entry &e) {
            LiveBlob b;
            b.class_path = e.class_path;
            b.id = entry_blob_id(e);
            (void)b64url_decode(e.b64_data, b.raw);
            return b;
        };

        {
            LeakWatch w;
            w.begin({own}, 0.0);
            check(w.step(4.0, {lb(own)}, host, game).empty(), "unchanged live data is quiet");
            // The host's copy shows up: reload the player's own.
            auto d = w.step(8.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].act == LeakWatch::Act::rerestore && d[0].attempt == 1 &&
                      d[0].good_entry.b64_data == own.b64_data && d[0].live.hash == hostHash,
                  "a change into the host's copy reloads the player's own blob");
            check(w.step(9.0, {lb(hostCopy)}, host, game).empty(), "no verdict while the reload settles");
            check(w.step(13.0, {lb(own)}, host, game).empty(), "the reload coming back to own data is quiet");
            // The player edits: accepted silently, and a later leak restores the edit, not the first blob.
            check(w.step(20.0, {lb(edited)}, host, game).empty(), "a change into anything else is the player's edit");
            d = w.step(25.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].good_entry.b64_data == edited.b64_data && d[0].attempt == 2,
                  "a later leak restores the edited blob");
            check(w.step(30.0, {lb(edited)}, host, game).empty(), "back to the edit: quiet");
        }
        {
            // A reload that does not hold: every judged sample is the host's copy again.
            LeakWatch w;
            w.begin({own}, 0.0);
            auto d = w.step(8.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].attempt == 1, "first reload");
            d = w.step(13.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].act == LeakWatch::Act::rerestore && d[0].attempt == 2, "second reload");
            d = w.step(18.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].act == LeakWatch::Act::rerestore && d[0].attempt == 3, "third reload");
            d = w.step(23.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].act == LeakWatch::Act::gave_up && d[0].attempt == LeakWatch::kMaxRerestore,
                  "reloads are bounded: the next leak gives up");
            check(w.step(28.0, {lb(edited)}, host, game).empty() && w.step(33.0, {lb(hostCopy)}, host, game).empty() &&
                      w.classes().empty(),
                  "a class that gave up is no longer watched");
        }
        {
            // The restored blob already was the host's copy: nothing to protect, edits are accepted.
            LeakWatch w;
            w.begin({hostCopy}, 0.0);
            check(w.step(5.0, {lb(edited)}, host, game).empty() && w.step(10.0, {lb(hostCopy)}, host, game).size() == 1,
                  "a blob that goes back to the host's copy after the player's edit is a leak");
            LeakWatch w2;
            w2.begin({hostCopy}, 0.0);
            check(w2.step(5.0, {lb(hostCopy)}, host, game).empty(), "restored host copy unchanged: quiet");
        }
        {
            // The host has not reported the class yet: judgement waits, then the change counts as an edit.
            LeakWatch w;
            w.begin({own}, 0.0);
            hostKnown = false;
            check(w.step(5.0, {lb(hostCopy)}, host, game).empty(), "unknown host copy defers the verdict");
            hostKnown = true;
            auto d = w.step(10.0, {lb(hostCopy)}, host, game);
            check(d.size() == 1 && d[0].act == LeakWatch::Act::rerestore, "the verdict applies once the host reports");

            LeakWatch w2;
            w2.begin({own}, 0.0);
            hostKnown = false;
            check(w2.step(5.0, {lb(hostCopy)}, host, game).empty() &&
                      w2.step(5.0 + LeakWatch::kUnknownGraceS - 1.0, {lb(hostCopy)}, host, game).empty(),
                  "still deferred inside the grace");
            check(w2.step(5.0 + LeakWatch::kUnknownGraceS + 1.0, {lb(hostCopy)}, host, game).empty(),
                  "after the grace the change is accepted as the player's own");
            hostKnown = true;
        }
        {
            // Uploads never carry the host's copy of a class whose own data differs.
            LeakWatch w;
            w.begin({own}, 0.0);
            std::vector<Entry> up{hostCopy, mk("/Game/Other_C", "x")};
            w.overlay(up, host, game);
            check(up[0].b64_data == own.b64_data && up[1].class_path == "/Game/Other_C",
                  "overlay swaps the host's copy for the own blob");
            std::vector<Entry> up2{edited};
            w.overlay(up2, host, game);
            check(up2[0].b64_data == edited.b64_data, "overlay leaves a player edit alone");
        }
        {
            LeakWatch w;
            w.begin({own}, 100.0);
            check(w.active(100.0 + LeakWatch::kWindowS - 1.0) && !w.active(100.0 + LeakWatch::kWindowS + 1.0),
                  "the watch ends after kWindowS");
            check(!w.sample_due(100.0 + 1.0) && w.sample_due(100.0 + LeakWatch::kFastGapS),
                  "first sample after the fast gap");
            (void)w.step(110.0, {lb(own)}, host, game);
            check(!w.sample_due(110.0 + LeakWatch::kFastGapS - 0.1) && w.sample_due(110.0 + LeakWatch::kFastGapS),
                  "fast cadence inside the first minute");
            (void)w.step(200.0, {lb(own)}, host, game);
            check(!w.sample_due(200.0 + LeakWatch::kFastGapS) && w.sample_due(200.0 + LeakWatch::kSlowGapS),
                  "slow cadence after it");
        }
    }

    // 10b. A change the player made is never undone, even when it equals a host hash
    {
        using namespace x0::modsub;
        auto mk = [](const std::string &bytes) {
            return Entry{"/Game/MCM/MWS_MCM_C", "bin",
                         b64url_encode(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size())};
        };
        auto lb = [](const Entry &e) {
            LiveBlob b;
            b.class_path = e.class_path;
            b.id = entry_blob_id(e);
            (void)b64url_decode(e.b64_data, b.raw);
            return b;
        };
        const Entry own = mk("own"), hostCopy = mk(std::string(200, 'H'));
        const uint64_t hostHash = entry_blob_id(hostCopy).hash;
        LeakWatch::HostFn host = [&](std::string_view, uint64_t h) {
            return h == hostHash ? HostCmp::same : HostCmp::other;
        };
        GameLoadTrack track;
        const std::string cls = own.class_path;
        LeakWatch::GameFn game = [&](std::string_view c, uint64_t h) { return track.by_game(c, h); };

        {
            // Before any step: an upload that equals the host's copy but did not come from a game load is left alone.
            LeakWatch w0;
            w0.begin({own}, 0.0);
            std::vector<Entry> upPlayer{hostCopy};
            w0.overlay(upPlayer, host, game);
            check(upPlayer[0].b64_data == hostCopy.b64_data,
                  "an upload equal to the host copy without a game load stays");
            track.on_game_load(cls, hostHash, 0.5);
            track.on_live(cls, hostHash, 0.6);
            std::vector<Entry> upGame{hostCopy};
            w0.overlay(upGame, host, game);
            check(upGame[0].b64_data == own.b64_data,
                  "after a game load the same blob is replaced by the player's own");
            track.on_nola_load(cls);
            track.on_live(cls, entry_blob_id(own).hash, 0.7);
        }

        // The player sets an option so that the blob equals the host's: no load event, so no revert.
        LeakWatch w;
        w.begin({own}, 0.0);
        track.on_live(cls, entry_blob_id(own).hash, 1.0);
        track.on_live(cls, hostHash, 5.0);
        check(w.step(5.0, {lb(hostCopy)}, host, game).empty(), "a host-equal blob the player produced is accepted");
        std::vector<Entry> up{hostCopy};
        w.overlay(up, host, game);
        check(up[0].b64_data == hostCopy.b64_data, "and it is uploaded as the player's own");
        const Entry back = mk("own-again");
        check(w.step(9.0, {lb(back)}, host, game).empty(), "later edits are still accepted");

        // The game's load event hands the host's blob: that one is a leak.
        LeakWatch w2;
        w2.begin({own}, 0.0);
        track.on_live(cls, entry_blob_id(own).hash, 20.0);
        track.on_game_load(cls, hostHash, 30.0);
        track.on_live(cls, hostHash, 31.0);
        auto d = w2.step(31.0, {lb(hostCopy)}, host, game);
        check(d.size() == 1 && d[0].act == LeakWatch::Act::rerestore,
              "a host copy that came through a game load is reloaded");
        std::vector<Entry> up2{hostCopy};
        w2.overlay(up2, host, game);
        check(up2[0].b64_data == own.b64_data, "and it is not uploaded");
    }

    // 10c. Game-load tracking
    {
        using x0::modsub::GameLoadTrack;
        GameLoadTrack t;
        check(!t.by_game("C", 1), "nothing is game-set before any event");
        t.on_live("C", 10, 1.0);
        check(!t.by_game("C", 10), "a first read with no load event is not the game's");
        t.on_game_load("C", 77, 5.0);
        check(t.by_game("C", 77), "the hash the load handed over counts");
        t.on_live("C", 20, 6.0);
        check(t.by_game("C", 20), "the first change within the settle time after a load is the game's");
        t.on_live("C", 30, 6.0 + GameLoadTrack::kSettleS + 1.0);
        check(!t.by_game("C", 30) && !t.by_game("C", 20) && !t.by_game("C", 77),
              "a later change without a load event clears the mark");
        t.on_live("C", 20, 40.0);
        check(!t.by_game("C", 20), "the player returning to the same bytes is not the game");
        // The first sample after a load can land after the settle window: the exact loaded bytes still count.
        t.on_game_load("D", 500, 100.0);
        t.on_live("D", 400, 100.0 - 1.0); // the class held something else before the event
        t.on_live("D", 500, 100.0 + GameLoadTrack::kSettleS + 30.0);
        check(t.by_game("D", 500), "the bytes the game loaded count even when sampled after the settle window");
        t.on_live("D", 600, 100.0 + GameLoadTrack::kSettleS + 40.0);
        check(!t.by_game("D", 500) && !t.by_game("D", 600), "a later non-load change still clears the load mark");
        t.on_live("D", 500, 100.0 + GameLoadTrack::kSettleS + 50.0);
        check(!t.by_game("D", 500), "and the player returning to those bytes afterwards is not the game");
        t.on_game_load("E", 700, 200.0);
        t.on_nola_load("E");
        t.on_live("E", 700, 200.0 + GameLoadTrack::kSettleS + 5.0);
        check(!t.by_game("E", 700), "NOLA's restore clears the loaded bytes too");

        t.on_game_load("C", 0, 50.0);
        t.on_nola_load("C");
        t.on_live("C", 55, 51.0);
        check(!t.by_game("C", 55), "NOLA's own restore is not the game's");
        check(!t.by_game("C", 0), "a zero hash never matches");
    }

    // 11. mod_meta.tsv profile mode
    {
        const std::string meta = "# kind\ttarget\tmode\textra\n"
                                 "subsystem\tPIR_ModWorldSubSystem_Main_C\tworld\tbuiltin\n"
                                 "subsystem\tBP_BackpacksPackInit_C\tplayer\tbuiltin\n"
                                 "subsystem\tMWS_MCM_C\t Profile \tbuiltin\r\n"
                                 "SUBSYSTEM\tOther_Profile_C\tprofile\n"
                                 "quest\tq_something\tprofile\n";
        const auto prof = x0::modsub::resolve_profile_tokens(meta);
        check(prof.size() == 2 && x0::modsub::is_denied("/Game/MCM/MWS_MCM_C", prof) &&
                  x0::modsub::is_denied("/Mod/Other_Profile_C", prof) &&
                  !x0::modsub::is_denied("/Game/BP_BackpacksPackInit_C", prof),
              "profile rows are parsed (case and padding ignored, other kinds and modes skipped)");
        const auto deny = x0::modsub::resolve_world_deny_tokens("", meta);
        check(deny.size() == 1 && x0::modsub::is_denied("/Game/PIR_ModWorldSubSystem_Main_C", deny) &&
                  !x0::modsub::is_denied("/Game/MCM/MWS_MCM_C", deny),
              "a profile class is not a world class: it is captured and restored like a player class");
    }

    // 12. Profile file: round trip, size bound, damage, forward compatibility
    {
        namespace fsx = std::filesystem;
        using namespace std::string_literals;
        using namespace x0::modsub;
        const fsx::path dir =
            fsx::temp_directory_path() / ("nola_profile_test_" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        fsx::remove_all(dir, ec);
        {
            ProfileStore st(dir);
            std::string out;
            check(!st.get("p1", "/Game/MCM/MWS_MCM_C", out), "no file: nothing to read");
            check(st.put("p1", "/Game/MCM/MWS_MCM_C", "mcm-bytes\0with-nul"s) == ProfilePut::stored,
                  "first blob is stored");
            check(st.put("p1", "/Game/Other_C", "other") == ProfilePut::stored, "second class goes into the same file");
            check(st.path_for("p1").extension() == ".sav" && fsx::exists(st.path_for("p1")), "the file is <ckey>.sav");
            check(st.put("p1", "/Game/MCM/MWS_MCM_C", "mcm-bytes\0with-nul"s) == ProfilePut::unchanged,
                  "an identical blob is not rewritten");
            const auto t0 = fsx::last_write_time(st.path_for("p1"));
            check(st.put("p1", "/Game/Other_C", "other") == ProfilePut::unchanged &&
                      fsx::last_write_time(st.path_for("p1")) == t0,
                  "unchanged leaves the file alone");
            check(st.put("p1", "/Game/Other_C", "other-2") == ProfilePut::stored, "a changed blob replaces its entry");

            ProfileStore st2(dir); // a fresh process reads it back
            check(st2.get("p1", "/Game/MCM/MWS_MCM_C", out) && out == "mcm-bytes\0with-nul"s,
                  "round trip keeps bytes, NUL included");
            check(st2.get("p1", "/Game/Other_C", out) && out == "other-2" && !st2.get("p1", "/Game/None_C", out),
                  "one entry per class");
            check(!st2.get("p2", "/Game/Other_C", out), "another player has its own file");

            // Arguments.
            check(st.put("../evil", "/Game/X_C", "x") == ProfilePut::bad_args &&
                      st.put("", "/Game/X_C", "x") == ProfilePut::bad_args &&
                      st.put("p1", "/Game/X_C", "") == ProfilePut::bad_args &&
                      st.put("p1", "bad;class", "x") == ProfilePut::bad_args &&
                      st.put("a.b", "/Game/X_C", "x") == ProfilePut::bad_args,
                  "a ckey that could leave the folder, an empty blob or an invalid class is refused");

            check(st.put(std::string(33, 'a'), "/Game/X_C", "x") == ProfilePut::bad_args &&
                      st.put(std::string(32, 'a'), "/Game/X_C", "x") == ProfilePut::stored &&
                      fsx::exists(st.path_for(std::string(32, 'a'))),
                  "a ckey longer than 32 characters is refused, 32 is the limit");

            // Another PC's copy arrives (cloud sync) while this one is cached.
            ProfileStore other(dir);
            check(other.put("p1", "/Game/Other_C", "synced-in-from-another-pc") == ProfilePut::stored,
                  "another writer");
            check(st.get("p1", "/Game/Other_C", out) && out == "synced-in-from-another-pc",
                  "a replaced file is re-read when its size or time changed");

            // No stray temp files.
            int tmp = 0;
            for (const auto &de : fsx::directory_iterator(dir))
                tmp += de.path().extension() == ".tmp" ? 1 : 0;
            check(tmp == 0, "atomic write leaves no temp files");
        }
        {
            // Size bound: the game keeps 10 MB per mod; neither a blob nor the file passes it.
            ProfileStore st(dir);
            const std::string big(kProfileMaxBytes + 1, 'b');
            check(st.put("big", "/Game/Big_C", big) == ProfilePut::too_big && !fsx::exists(st.path_for("big")),
                  "a blob over the cap is refused and nothing is written");
            const std::string six(6 * 1024 * 1024, 'x'), five(5 * 1024 * 1024, 'y');
            check(st.put("big", "/Game/A_C", six) == ProfilePut::stored, "a 6 MiB blob fits");
            check(st.put("big", "/Game/B_C", five) == ProfilePut::too_big,
                  "a second blob that passes the file cap is refused");
            std::string out;
            check(st.get("big", "/Game/A_C", out) && out == six && !st.get("big", "/Game/B_C", out),
                  "the refused blob left the file as it was");
            check(fsx::file_size(st.path_for("big")) <= kProfileMaxBytes, "the file never passes the cap");
            std::vector<ProfileEntry> many;
            for (size_t i = 0; i <= kMaxEntries; ++i)
                many.push_back({"/Game/C" + std::to_string(i), "x"});
            check(encode_profile(many).empty(), "more than kMaxEntries entries do not encode");
            many.pop_back();
            std::vector<ProfileEntry> back;
            check(!encode_profile(many).empty() && decode_profile(encode_profile(many), back) &&
                      back.size() == kMaxEntries,
                  "kMaxEntries entries do");
        }
        {
            // A damaged file reads as empty, is kept as .bad and replaced on the next write.
            ProfileStore st(dir);
            const fsx::path p = st.path_for("p1");
            std::string bytes;
            {
                std::ifstream in(p, std::ios::binary);
                bytes.assign(std::istreambuf_iterator<char>(in), {});
            }
            bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 0x5A);
            {
                std::ofstream o(p, std::ios::binary | std::ios::trunc);
                o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            }
            ProfileStore fresh(dir);
            std::string out;
            bool corrupt = false;
            check(!fresh.get("p1", "/Game/Other_C", out, &corrupt) && corrupt,
                  "a damaged file reads as empty and is flagged");
            auto badCopies = [&]() {
                std::vector<std::string> v;
                for (const auto &de : fsx::directory_iterator(dir))
                    if (de.path().extension() == ".bad")
                        v.push_back(de.path().filename().string());
                return v;
            };
            check(fresh.put("p1", "/Game/Other_C", "after-damage", &corrupt) == ProfilePut::stored && corrupt &&
                      badCopies().size() == 1 && badCopies()[0].rfind("p1.sav.", 0) == 0,
                  "the next write keeps the damaged file as a stamped .bad copy");
            check(fresh.get("p1", "/Game/Other_C", out, &corrupt) && out == "after-damage" && !corrupt,
                  "and the profile is readable again");
            // Damage again, several times: older copies are kept distinct, but only the newest few.
            for (int round = 0; round < 5; ++round)
            {
                {
                    std::ofstream o(p, std::ios::binary | std::ios::trunc);
                    o << "not a profile " << round;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
                ProfileStore again(dir);
                check(again.put("p1", "/Game/Other_C", "round-" + std::to_string(round)) == ProfilePut::stored,
                      "a repeated damage is replaced again");
            }
            check(badCopies().size() == 3, "older .bad copies are bounded to the newest three");
            std::string newestBad;
            for (const auto &n : badCopies())
                newestBad = std::max(newestBad, n);
            std::string txt;
            {
                std::ifstream in(dir / newestBad, std::ios::binary);
                txt.assign(std::istreambuf_iterator<char>(in), {});
            }
            check(txt == "not a profile 4", "the newest .bad copy is the latest damage");
        }
        {
            // A file another process holds for a moment is not damage: nothing is renamed or rewritten.
            ProfileStore st(dir);
            const fsx::path p = st.path_for("p1");
            const auto before = fsx::file_size(p);
            std::string out;
            check(st.get("p1", "/Game/Other_C", out) && out == "round-4", "readable before the lock");
            ProfileStore other(dir);
            // Readers are refused but the file could still be replaced: the case a careless writer would overwrite.
            HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            check(h != INVALID_HANDLE_VALUE, "test holds the file exclusively");
            bool corrupt = true;
            const size_t badBefore = [&]() {
                size_t n = 0;
                for (const auto &de : fsx::directory_iterator(dir))
                    n += de.path().extension() == ".bad" ? 1 : 0;
                return n;
            }();
            check(!other.get("p1", "/Game/Other_C", out, &corrupt) && !corrupt,
                  "a held file reads as nothing, not as damaged");
            check(other.put("p1", "/Game/New_C", "new-class", &corrupt) == ProfilePut::io_error && !corrupt,
                  "a held file is not rewritten with one class");
            size_t badNow = 0;
            for (const auto &de : fsx::directory_iterator(dir))
                badNow += de.path().extension() == ".bad" ? 1 : 0;
            check(badNow == badBefore && fsx::exists(p) && fsx::file_size(p) == before,
                  "the held file was neither renamed nor changed");
            CloseHandle(h);
            check(other.put("p1", "/Game/New_C", "new-class") == ProfilePut::stored &&
                      other.get("p1", "/Game/Other_C", out) && out == "round-4" && other.get("p1", "/Game/New_C", out),
                  "once released the earlier classes are still there");
        }
        {
            // A newer build's file: unknown record tags and unknown entry fields are skipped.
            nola::tlv::Writer body;
            body.write_u16(profile_tag::kVersion, 7);
            body.write_str(99, "future-field");
            nola::tlv::Writer inner;
            inner.write_str(profile_tag::kClass, "/Game/Future_C");
            inner.write_str(77, "future-entry-field");
            inner.write_str(profile_tag::kBlob, "future-bytes");
            body.write_span(profile_tag::kEntry, inner.bytes());
            const auto frame = nola::tlv::pack_frame(body.bytes());
            std::vector<ProfileEntry> got;
            check(decode_profile(std::string_view(reinterpret_cast<const char *>(frame.data()), frame.size()), got) &&
                      got.size() == 1 && got[0].class_path == "/Game/Future_C" && got[0].blob == "future-bytes",
                  "unknown tags and versions are skipped when decoding");
            std::vector<uint8_t> trunc(frame.begin(), frame.end() - 3);
            check(!decode_profile(std::string_view(reinterpret_cast<const char *>(trunc.data()), trunc.size()), got) &&
                      got.empty(),
                  "a truncated frame is rejected");
        }
        fsx::remove_all(dir, ec);
    }

    std::printf("modbus selftest: %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
