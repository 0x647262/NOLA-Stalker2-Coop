#include "../common/x0_stub.h"
#include "nola_mod_api.h"
#include "s2x_hot_reg.h"
#include "s2x_modbus.h"
#include "s2x_modsub.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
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

    std::printf("modbus selftest: %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
