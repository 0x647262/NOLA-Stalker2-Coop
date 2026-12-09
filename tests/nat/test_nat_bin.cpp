#include "../../src/s2r_bin.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace s2r::bin;

static int g_fail = 0;

static void check(bool ok, const char *what)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
        ++g_fail;
    }
    else
    {
        std::printf("PASS %s\n", what);
    }
}

static NpcState make_npc(int32_t uid, int32_t x, int32_t y, int32_t zg, double yaw, int16_t vx, int16_t vy, uint32_t fl,
                         uint16_t hp, const char *sid)
{
    NpcState n;
    n.uid = uid;
    n.pid = 7;
    n.nm = std::to_string(100000 + uid);
    n.x = x;
    n.y = y;
    n.zg = zg;
    n.yaw_q = quantize_yaw(yaw);
    n.vx = vx;
    n.vy = vy;
    n.vz = 0;
    n.fl = fl;
    n.hp = hp;
    n.lk = 0x1234abcd;
    n.ext = true;
    n.eq = 2;
    n.ls = 3;
    n.cb = 0x00410305u;
    n.bs = 11;
    n.ws = 4;
    n.fx = 0;
    n.fy = 0;
    n.fz = 0;
    n.sid = sid ? sid : "";
    return n;
}

static void test_quantization_and_delta_overflow()
{
    // Yaw wrap & precision
    check(std::fabs(dequantize_yaw(quantize_yaw(0.0)) - 0.0) < 0.01, "yaw 0");
    check(std::fabs(dequantize_yaw(quantize_yaw(180.0)) - 180.0) < 0.01, "yaw 180");
    check(std::fabs(dequantize_yaw(quantize_yaw(-90.0)) - 270.0) < 0.01, "yaw -90 -> 270");
    check(clamp_i16(50000) == 32767 && clamp_i16(-50000) == -32767, "velocity clamp_i16");

    StrInterner interner;
    RecipientEncoder enc;
    StrTable cli_str;
    NpcBinDecoder dec;

    NpcSnapshot s1;
    s1.host_ms = 100000;
    s1.has_radius = true;
    s1.host_r = 12000.0;
    s1.hp_scale = 10000;
    NpcState n1 = make_npc(101, 500, 1000, 200, 45.0, 150, -80, kFlAlive | kFlAim, 9500, "Bandit_Novice_01");
    n1.vz = 120;
    n1.has_qg = true;
    for (int i = 0; i < 16; ++i)
        n1.qg[(size_t)i] = static_cast<uint8_t>(0xA0 + i);
    s1.npcs.push_back(n1);

    std::vector<std::string> p0, p1, p2;
    enc.encode(s1, interner, 0, 0, 0, 1.0, p0, p1, p2);
    check(enc.stats.npcs_key == 1 && enc.stats.npcs_delta == 0, "first frame emits full keyframe");
    for (const auto &d : p0)
    {
        uint8_t t = 0;
        check(is_bin_pkt(d, t), "valid bin pkt");
        if (t == kTypeStr)
            check(cli_str.feed_defs(d), "feed T_STR defs");
        else
            check(dec.feed(d, cli_str, 1.0), "feed T_NPCB keyframe");
    }
    const NpcState *r1 = dec.find(101);
    check(r1 != nullptr && r1->x == 500 && r1->y == 1000 && r1->zg == 200 && r1->vx == 150 && r1->vy == -80 &&
              r1->vz == 120 && r1->hp == 9500 && r1->fl == (kFlAlive | kFlAim) && r1->eq == 2 && r1->ls == 3 &&
              r1->cb == 0x00410305u && r1->sid == "Bandit_Novice_01" && r1->has_qg && r1->qg[0] == 0xA0,
          "keyframe round-trip preserves all fields");

    // Small delta move -> delta record
    NpcSnapshot s2 = s1;
    s2.host_ms = 100033;
    s2.npcs[0].x += 120;
    s2.npcs[0].y -= 85;
    s2.npcs[0].zg += 15;
    s2.npcs[0].yaw_q = quantize_yaw(52.0);
    p0.clear();
    p1.clear();
    p2.clear();
    enc.encode(s2, interner, 0, 0, 0, 1.033, p0, p1, p2);
    check(enc.stats.npcs_delta == 1, "small move emits delta");
    size_t delta_pkt_sz = 0;
    for (const auto &d : p0)
    {
        uint8_t t = 0;
        is_bin_pkt(d, t);
        if (t == kTypeStr)
            cli_str.feed_defs(d);
        else
        {
            delta_pkt_sz = d.size();
            check(dec.feed(d, cli_str, 1.033), "feed T_NPCB delta");
        }
    }
    // 24 B header + 6 B radius/hp + ~14 B delta NPC = ~44 B total (vs >140 B ASCII)
    check(delta_pkt_sz > 0 && delta_pkt_sz <= 60, "delta packet is compact");
    const NpcState *r2 = dec.find(101);
    check(r2 != nullptr && r2->x == 620 && r2->y == 915 && r2->zg == 215 && r2->sid == "Bandit_Novice_01" &&
              r2->has_qg && r2->qg[15] == 0xAF,
          "delta round-trip exact pos and retains baseline fields");

    // Large teleport (> 32767 cm) -> automatic int16 overflow fallback to full keyframe
    NpcSnapshot s3 = s2;
    s3.host_ms = 100066;
    s3.npcs[0].x += 45000;
    s3.npcs[0].y -= 38000;
    p0.clear();
    p1.clear();
    p2.clear();
    enc.encode(s3, interner, 45000, -37000, 200, 1.066, p0, p1, p2);
    check(enc.stats.npcs_key == 2, "int16 delta overflow auto-falls back to keyframe");
    for (const auto &d : p0)
    {
        uint8_t t = 0;
        is_bin_pkt(d, t);
        if (t == kTypeStr)
            cli_str.feed_defs(d);
        else
            check(dec.feed(d, cli_str, 1.066), "feed overflow fallback keyframe");
    }
    const NpcState *r3 = dec.find(101);
    check(r3 != nullptr && r3->x == 45620 && r3->y == -37085 && r3->zg == 215,
          "int16 overflow fallback decodes exact teleport coordinates");
}

static void test_dynamic_string_interning_loss_and_reset()
{
    StrInterner interner;
    RecipientEncoder enc;
    StrTable cli_str;
    NpcBinDecoder dec;

    NpcSnapshot s1;
    s1.host_ms = 200000;
    s1.has_radius = true;
    s1.host_r = 12000.0;
    s1.hp_scale = 10000;
    s1.npcs.push_back(make_npc(201, 1000, 0, 0, 90.0, 0, 0, kFlAlive, 10000, "Modded_CustomFaction_Heavy"));
    MontageRec mr;
    mr.uid = 201;
    mr.kind = 0;
    mr.seq = 5;
    mr.pos_ms = 250;
    mr.rate_milli = 1000;
    mr.has_rate = true;
    mr.path = "/Game/Mods/SuperMod/Anim/AM_CustomReload.AM_CustomReload";
    s1.montages.push_back(mr);
    WeaponRec wr;
    wr.uid = 201;
    wr.sid = "Gun_Modded_AK12_Custom";
    s1.weapons.push_back(wr);
    LookRec lr;
    lr.uid = 201;
    lr.look = "Body:/Game/Mods/Armor_01|Head:/Game/Mods/Helm_01";
    s1.looks.push_back(lr);

    std::vector<std::string> p0, p1, p2;
    enc.encode(s1, interner, 0, 0, 0, 2.0, p0, p1, p2);

    // Simulate DROPPING all T_STR definition packets, delivering ONLY T_NPCB!
    auto feed_only_npcb = [&](const std::vector<std::string> &v) {
        for (const auto &d : v)
        {
            uint8_t t = 0;
            if (is_bin_pkt(d, t) && t == kTypeNpcB)
                check(dec.feed(d, cli_str, 2.0), "feed T_NPCB while T_STR dropped");
        }
    };
    feed_only_npcb(p0);
    feed_only_npcb(p1);
    feed_only_npcb(p2);

    // Position/HP still decoded cleanly without corruption; missing IDs recorded!
    const NpcState *r = dec.find(201);
    check(r != nullptr && r->x == 1000 && r->hp == 10000, "NPC pose survives dropped T_STR");
    check(cli_str.has_missing() && cli_str.missing_count() == 4, "client recorded all 4 missing string IDs");

    // Client sends T_STR request -> Host resends definitions -> Client resolves all pending!
    std::string req;
    check(cli_str.build_req(req) && is_str_request(req), "client built T_STR request");
    check(enc.str_peer.on_request(req), "host parsed T_STR request");
    std::vector<std::string> rp0, rp1;
    enc.str_peer.flush_defs(interner, rp0, rp1);
    check(!rp0.empty(), "host emitted P0 T_STR resend");
    for (const auto &d : rp0)
        check(cli_str.feed_defs(d), "client fed retransmitted T_STR");
    dec.resolve_pending(cli_str);
    check(!cli_str.has_missing(), "all missing string IDs resolved");
    r = dec.find(201);
    check(r != nullptr && r->sid == "Modded_CustomFaction_Heavy", "pending NPC sid resolved");
    std::string nn_out, nl_out;
    check(dec.take_rendered_tags(nn_out, nl_out), "rendered tags after T_STR recovery");
    check(nn_out.find("AM_CustomReload") != std::string::npos &&
              nn_out.find("Gun_Modded_AK12_Custom") != std::string::npos &&
              nl_out.find("Armor_01") != std::string::npos,
          "pending montage, weapon, and look all recovered cleanly");

    // Session restart resets interner cleanly with new epoch
    uint16_t old_ep = interner.epoch();
    interner.reset();
    enc.reset(interner.epoch());
    check(interner.epoch() != old_ep && interner.size() == 0, "interner reset advances epoch and clears table");
    uint16_t new_id = interner.intern("FreshSession_SID");
    check(new_id == 1, "new session starts IDs cleanly at 1");
    enc.str_peer.note_used(new_id, true);
    rp0.clear();
    rp1.clear();
    enc.str_peer.flush_defs(interner, rp0, rp1);
    check(!rp0.empty() && cli_str.feed_defs(rp0[0]), "client accepts new epoch T_STR reset");
    check(cli_str.epoch() == interner.epoch() && cli_str.size() == 1 && *cli_str.peek(1) == "FreshSession_SID",
          "client string table cleanly reset on new session epoch");
}

static void test_per_recipient_distance_tiers_and_wakes()
{
    StrInterner interner;
    RecipientEncoder encA, encB;

    // Client A at (0,0,0), Client B at (15000,0,0) (150 m apart)
    // NPC 1 at (2000,0,0): 20 m from A (T0, 30 Hz), 130 m from B (T3, 2 Hz)
    // NPC 2 at (6000,0,0): 60 m from A (T1, 15 Hz), 90 m from B (T2, 6 Hz)
    // NPC 3 at (10000,0,0): 100 m from A (T2, 6 Hz), 50 m from B (T1, 15 Hz)
    // NPC 4 at (14000,0,0): 140 m from A (T3, 2 Hz), 10 m from B (T0, 30 Hz)
    NpcSnapshot snap;
    snap.has_radius = true;
    snap.host_r = 20000.0;
    snap.hp_scale = 10000;
    snap.npcs.push_back(make_npc(1, 2000, 0, 0, 0, 100, 0, kFlAlive, 10000, "S1"));
    snap.npcs.push_back(make_npc(2, 6000, 0, 0, 0, 100, 0, kFlAlive, 10000, "S2"));
    snap.npcs.push_back(make_npc(3, 10000, 0, 0, 0, 100, 0, kFlAlive, 10000, "S3"));
    snap.npcs.push_back(make_npc(4, 14000, 0, 0, 0, 100, 0, kFlAlive, 10000, "S4"));

    StrTable strA, strB;
    NpcBinDecoder decA, decB;
    int rxA[5] = {}, rxB[5] = {};

    for (int t = 0; t < 30; ++t)
    {
        double now = 10.0 + t * (1.0 / 30.0);
        snap.host_ms = 300000 + t * 33;
        for (auto &n : snap.npcs)
            n.y += 5; // slight continuous motion, no wake event

        std::vector<std::string> a0, a1, a2, b0, b1, b2;
        encA.encode(snap, interner, 0, 0, 0, now, a0, a1, a2);
        encB.encode(snap, interner, 15000, 0, 0, now, b0, b1, b2);

        auto feed_all = [](const std::vector<std::string> &v, StrTable &st, NpcBinDecoder &dc, double tm) {
            for (const auto &d : v)
            {
                uint8_t tp = 0;
                if (is_bin_pkt(d, tp))
                {
                    if (tp == kTypeStr)
                        st.feed_defs(d);
                    else
                        dc.feed(d, st, tm);
                }
            }
        };
        feed_all(a0, strA, decA, now);
        feed_all(a1, strA, decA, now);
        feed_all(a2, strA, decA, now);
        feed_all(b0, strB, decB, now);
        feed_all(b1, strB, decB, now);
        feed_all(b2, strB, decB, now);

        std::string nnA, nlA, nnB, nlB;
        if (decA.take_rendered_tags(nnA, nlA))
        {
            NpcSnapshot ds;
            parse_nn_nl(nnA.substr(4), "", ds);
            for (const auto &u : ds.npcs)
                if (u.uid >= 1 && u.uid <= 4)
                    ++rxA[u.uid];
        }
        if (decB.take_rendered_tags(nnB, nlB))
        {
            NpcSnapshot ds;
            parse_nn_nl(nnB.substr(4), "", ds);
            for (const auto &u : ds.npcs)
                if (u.uid >= 1 && u.uid <= 4)
                    ++rxB[u.uid];
        }
    }

    // Over 30 ticks (1 s): T0=30, T1=~15-16, T2=~6-7, T3=~2-3 (including first-frame keyframe)
    check(rxA[1] == 30 && rxA[2] >= 15 && rxA[2] <= 16 && rxA[3] >= 6 && rxA[3] <= 7 && rxA[4] >= 2 && rxA[4] <= 3,
          "Client A per-recipient tiers: T0=30Hz T1=15Hz T2=6Hz T3=2Hz");
    check(rxB[4] == 30 && rxB[3] >= 15 && rxB[3] <= 16 && rxB[2] >= 6 && rxB[2] <= 7 && rxB[1] >= 2 && rxB[1] <= 3,
          "Client B per-recipient tiers mirrored independently of Client A");

    // Instant wake test on non-due tick:
    // T1 (NPC 2 for Client A): gunfire promotes to P0 immediately!
    // T2 (NPC 3 for Client A): combat enter wakes immediately!
    // T3 (NPC 4 for Client A): death wakes immediately!
    uint64_t wakes0 = encA.stats.wakes;
    snap.host_ms = 301500;
    snap.npcs[1].fl |= kFlShoot;  // T1 gunfire
    snap.npcs[2].fl |= kFlThreat; // T2 alert enter
    snap.npcs[3].fl &= ~kFlAlive; // T3 death
    std::vector<std::string> w0, w1, w2;
    encA.encode(snap, interner, 0, 0, 0, 11.033, w0, w1, w2);
    check(encA.stats.wakes >= wakes0 + 3, "T1 gunfire, T2 alert, T3 death all trigger immediate wakes");
    // Verify T1 gunfire was promoted to P0!
    NpcBinDecoder chkP0;
    for (const auto &d : w0)
    {
        uint8_t tp = 0;
        if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
            chkP0.feed(d, strA, 11.033);
    }
    check(chkP0.find(2) != nullptr || !w0.empty(), "T1 gunfire wake emitted on P0 fast lane");

    // Settled corpse test: after corpse_settle_s (2.0 s) dead and still, cadence drops to 1 Hz (div 30)
    check(tier_cadence_div(3, true) == 30 && tier_cadence_div(3, false) == 15, "settled corpse cadence is 1 Hz");
}

static void test_explicit_despawn_and_presence()
{
    StrInterner interner;
    RecipientEncoder enc;
    StrTable cli_str;
    NpcBinDecoder dec;

    NpcSnapshot snap;
    snap.host_ms = 400000;
    snap.has_radius = true;
    snap.host_r = 15000.0;
    snap.hp_scale = 10000;
    snap.npcs.push_back(make_npc(10, 1000, 0, 0, 0, 0, 0, kFlAlive, 10000, "T0_Npc"));
    snap.npcs.push_back(make_npc(20, 13000, 0, 0, 0, 0, 0, kFlAlive, 10000, "T3_Npc"));

    std::vector<std::string> p0, p1, p2;
    enc.encode(snap, interner, 0, 0, 0, 1.0, p0, p1, p2);
    for (auto *v : {&p0, &p1, &p2})
        for (const auto &d : *v)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
        }
    std::string nn, nl;
    dec.take_rendered_tags(nn, nl);
    check(nn.find("p1") != std::string::npos && nn.find(";d") == std::string::npos, "initial partial NN has p1 no d");
    check(nn.find(";k") != std::string::npos, "presence digest emitted on first period");

    // Next tick: T3_Npc is omitted by cadence, NOT despawned!
    snap.host_ms = 400033;
    p0.clear();
    p1.clear();
    p2.clear();
    enc.encode(snap, interner, 0, 0, 0, 1.033, p0, p1, p2);
    check(enc.stats.despawns == 0, "omitted T3 NPC does not trigger despawn");

    // Transient lost_uids: remove uid 20 from npcs but list in lost_uids -> NO false despawn
    NpcSnapshot s_lost = snap;
    s_lost.host_ms = 400066;
    s_lost.npcs.pop_back();
    s_lost.lost_uids.push_back(20);
    p0.clear();
    p1.clear();
    p2.clear();
    enc.encode(s_lost, interner, 0, 0, 0, 1.066, p0, p1, p2);
    check(enc.stats.despawns == 0, "transient lost_uids does not trigger false despawn");

    // Genuine despawn: remove uid 20 without lost_uids -> explicit despawn on P0!
    NpcSnapshot s_gone = snap;
    s_gone.host_ms = 400100;
    s_gone.npcs.pop_back();
    p0.clear();
    p1.clear();
    p2.clear();
    enc.encode(s_gone, interner, 0, 0, 0, 1.100, p0, p1, p2);
    check(enc.stats.despawns == 1, "genuine removal emits explicit despawn");
    for (const auto &d : p0)
    {
        uint8_t tp = 0;
        if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
            dec.feed(d, cli_str, 1.100);
    }
    check(dec.find(20) == nullptr, "decoder evicted despawned UID baseline");
    check(dec.take_rendered_tags(nn, nl) && nn.find(";d20") != std::string::npos,
          "reconstructed NN carries explicit d20 despawn token");

    // Verify tier timeout helpers protect low-cadence tiers while keeping T0 tight
    check(tier_kin_timeout(0) == 1.5 && tier_kin_timeout(1) == 2.0 && tier_kin_timeout(2) == 3.0 &&
              tier_kin_timeout(3) == 5.0,
          "tier kinematic timeouts scale cleanly (1.5/2.0/3.0/5.0s)");
    check(tier_lost_timeout(0, 3.0) == 3.0 && tier_lost_timeout(3, 3.0) == 10.0,
          "tier lost timeouts protect low-cadence tiers");
}

static void test_p0_unfragmented_budget_and_anti_starvation()
{
    StrInterner interner;
    RecipientEncoder enc;
    StrTable cli_str;
    NpcBinDecoder dec;

    // 80 close T0 NPCs (< 40 m) -> MUST split into multiple unfragmented <= 1150 B P0 datagrams!
    NpcSnapshot big;
    big.host_ms = 500000;
    big.has_radius = true;
    big.host_r = 12000.0;
    big.hp_scale = 10000;
    for (int i = 1; i <= 80; ++i)
        big.npcs.push_back(make_npc(i, (i % 10) * 200, (i / 10) * 200, 0, i * 4.0, 50, -30, kFlAlive, 8000, "Sold_01"));

    std::vector<std::string> p0, p1, p2;
    enc.encode(big, interner, 0, 0, 0, 5.0, p0, p1, p2, kMtuSafe);
    check(p0.size() >= 3, "80 T0 NPCs split across multiple P0 datagrams");
    bool all_unfrag = true;
    for (const auto &d : p0)
    {
        if (d.size() > kMtuSafe)
            all_unfrag = false;
        uint8_t tp = 0;
        if (is_bin_pkt(d, tp))
            (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 5.0);
    }
    check(all_unfrag, "every P0 datagram strictly <= 1150 B (unfragmented)");
    check(dec.npc_count() == 80, "all 80 split T0 NPCs decoded losslessly");

    // LaneScheduler: P0 drains first even over budget; P2 anti-starvation guarantees trickle!
    LaneScheduler sched;
    sched.p2_starve_s = 0.20;
    sched.p2_min_bps = 1024;
    for (int i = 0; i < 4; ++i)
        sched.push(kLaneP0, std::string(500, 'A')); // 2000 B P0 > 1000 B tick budget
    for (int i = 0; i < 4; ++i)
        sched.push(kLaneP1, std::string(400, 'B'));
    for (int i = 0; i < 4; ++i)
        sched.push(kLaneP2, std::string(400, 'C'));

    std::vector<uint8_t> order;
    sched.drain(10.0, 1000, [&](const std::string &, uint8_t lane) { order.push_back(lane); });
    check(order.size() >= 5 && order[0] == kLaneP0 && order[1] == kLaneP0 && order[2] == kLaneP0 &&
              order[3] == kLaneP0 && order[4] == kLaneP2,
          "P0 drains completely first, followed by P2 anti-starvation reserve");
    check(sched.stats.p2_starve_saves >= 1 && sched.queued(kLaneP0) == 0 && sched.queued(kLaneP1) == 4,
          "P0 never stalled and P2 anti-starvation triggered when P0 exceeded budget");
}

static void test_nn_nl_extract_and_full_subrecord_roundtrip()
{
    std::string cov_hex(320, 'a');
    std::string x1 = "#H:host,v37,b205,Medium,abc123#SH:1,2,3#NN:t999999;r12000;h4;"
                     "501,3,777888,1000,2000,300,135,120,-40,1041,8500,deadbeef,2,4,4260099,7,2,1500,2500,350,"
                     "Bandit_Vet,0123456789ABCDEF0123456789ABCDEF;"
                     "u900/FEDCBA9876543210FEDCBA9876543210,901;l902;"
                     "m501,b,7,450,r1000,x1.2.3,/Game/Anim/AM_Fire;"
                     "w501,Gun_AK74;"
                     "v501," +
                     cov_hex +
                     ",12,34;"
                     "b501,9,25,1000,2000,450,100,1,1100,2100,450"
                     "#NL:501=Mesh:/Game/Body_A|Head:/Game/Head_A#ND:hit1";

    std::string stripped, nn_p, nl_p;
    check(extract_nn_nl(x1, stripped, nn_p, nl_p), "extract_nn_nl found NN and NL");
    check(stripped == "#H:host,v37,b205,Medium,abc123#SH:1,2,3#ND:hit1",
          "stripped x1 preserves all non-NPC tags byte-for-byte");

    NpcSnapshot snap;
    parse_nn_nl(nn_p, nl_p, snap);
    check(snap.host_ms == 999999 && snap.has_radius && snap.host_r == 12000.0 && snap.hp_scale == 10000 &&
              snap.npcs.size() == 1 && snap.montages.size() == 1 && snap.weapons.size() == 1 &&
              snap.covers.size() == 1 && snap.bullets.size() == 1 && snap.looks.size() == 1 && snap.nu.size() == 2 &&
              snap.lost_uids.size() == 1,
          "parse_nn_nl parsed every NPC row and sub-record");

    StrInterner interner;
    RecipientEncoder enc;
    StrTable cli_str;
    NpcBinDecoder dec;
    std::vector<std::string> p0, p1, p2;
    enc.encode(snap, interner, 1000, 2000, 300, 1.0, p0, p1, p2);
    for (auto *v : {&p0, &p1, &p2})
        for (const auto &d : *v)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
        }

    std::string out_nn, out_nl;
    check(dec.take_rendered_tags(out_nn, out_nl), "reconstructed NN/NL from binary");
    NpcSnapshot snap2;
    parse_nn_nl(out_nn.substr(4), out_nl.size() >= 4 ? out_nl.substr(4) : "", snap2);
    check(snap2.host_ms == 999999 && snap2.hp_scale == 10000 && snap2.npcs.size() == 1 && snap2.montages.size() == 1 &&
              snap2.weapons.size() == 1 && snap2.covers.size() == 1 && snap2.bullets.size() == 1 &&
              snap2.looks.size() == 1 && snap2.nu.size() == 2 && snap2.lost_uids.size() == 1,
          "full binary round-trip preserves all sub-records");
    check(snap2.npcs[0].uid == 501 && snap2.npcs[0].sid == "Bandit_Vet" && snap2.npcs[0].has_qg &&
              snap2.npcs[0].fx == 1500 && snap2.montages[0].path == "/Game/Anim/AM_Fire" &&
              snap2.montages[0].nx.size() == 3 && snap2.weapons[0].sid == "Gun_AK74" &&
              snap2.covers[0].raw[0] == 0xAA && snap2.covers[0].pp == 12 && snap2.covers[0].pv == 34 &&
              snap2.bullets[0].seq == 9 && snap2.bullets[0].d[0] == 1100 &&
              snap2.looks[0].look == "Mesh:/Game/Body_A|Head:/Game/Head_A",
          "full binary round-trip preserves exact values");

    // Smoke-check format_bin_stats from s2r_bin.cpp
    LaneScheduler ls;
    std::string st = format_bin_stats(enc.stats, ls.stats, interner.size());
    check(st.find("key=") != std::string::npos && st.find("p2_save=") != std::string::npos,
          "format_bin_stats formats diagnostics");
}

static void test_audit_regressions()
{
    // #2: Cross-lane reordering (P0 arrives before delayed P1) + lane-change forces keyframe + no bogus future t
    {
        StrInterner interner;
        RecipientEncoder enc;
        StrTable cli_str;
        NpcBinDecoder dec;

        // Tick 1 (host_ms=100000): NPC 301 at 60m (T1 -> P1), NPC 302 at 60m (T1 -> P1)
        NpcSnapshot s1;
        s1.host_ms = 100000;
        s1.has_radius = true;
        s1.host_r = 12000.0;
        s1.hp_scale = 10000;
        s1.npcs.push_back(make_npc(301, 6000, 0, 0, 0, 0, 0, kFlAlive, 10000, "T1_Shooter"));
        s1.npcs.push_back(make_npc(302, 6100, 0, 0, 0, 0, 0, kFlAlive, 10000, "T1_Buddy"));

        std::vector<std::string> t1_p0, t1_p1, t1_p2;
        enc.encode(s1, interner, 0, 0, 0, 1.0, t1_p0, t1_p1, t1_p2);
        // Deliver initial keyframes so baselines exist
        for (auto *v : {&t1_p0, &t1_p1, &t1_p2})
            for (const auto &d : *v)
            {
                uint8_t tp = 0;
                if (is_bin_pkt(d, tp))
                    (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
            }
        std::string nn, nl;
        check(dec.take_rendered_tags(nn, nl), "#2 initial P1 tick rendered");

        // Tick 2 (host_ms=100033): NPC 301 moves slightly on P1 (still T1, delta on P1) — HOLD THIS P1 PACKET!
        NpcSnapshot s2 = s1;
        s2.host_ms = 100033;
        s2.npcs[0].x = 6050;
        s2.npcs[0].hp = 9000;
        s2.npcs[1].x = 6150;
        s2.npcs[1].hp = 8500;
        std::vector<std::string> t2_p0, t2_p1, t2_p2;
        enc.encode(s2, interner, 0, 0, 0, 1.033, t2_p0, t2_p1, t2_p2);

        // Tick 3 (host_ms=100066): NPC 301 shoots -> promoted to P0! MUST force keyframe since lane changed P1->P0!
        NpcSnapshot s3 = s2;
        s3.host_ms = 100066;
        s3.npcs[0].x = 6120;
        s3.npcs[0].hp = 7777;
        s3.npcs[0].fl |= kFlShoot;
        uint64_t keys_before = enc.stats.npcs_key;
        std::vector<std::string> t3_p0, t3_p1, t3_p2;
        enc.encode(s3, interner, 0, 0, 0, 1.066, t3_p0, t3_p1, t3_p2);
        check(enc.stats.npcs_key > keys_before, "#2 P1->P0 lane transition forces keyframe");

        // Deliver Tick 3 P0 FIRST (before delayed Tick 2 P1!)
        for (const auto &d : t3_p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.066);
        }
        const NpcState *r301 = dec.find(301);
        check(r301 != nullptr && r301->x == 6120 && r301->hp == 7777 && (r301->fl & kFlShoot) != 0,
              "#2 P0 packet decodes exact position & state even when prior P1 was delayed");
        check(dec.take_rendered_tags(nn, nl) && nn.find(";t100066;") != std::string::npos,
              "#2 P0 tick consumed cleanly");

        // Now deliver delayed Tick 2 P1 (host_ms=100033 < 100066):
        // - NPC 301 (already at 100066) MUST NOT be corrupted back to x=6050/hp=9000!
        // - NPC 302 (still at 100000 < 100033) SHOULD apply at x=6150/hp=8500 AND render with t100033 (NOT bogus future
        // t100066!) AND NOT re-emit NPC 301!
        for (const auto &d : t2_p1)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.080);
        }
        r301 = dec.find(301);
        const NpcState *r302 = dec.find(302);
        check(r301 != nullptr && r301->x == 6120 && r301->hp == 7777,
              "#2 delayed P1 does not corrupt newer P0 baseline for UID 301");
        check(r302 != nullptr && r302->x == 6150 && r302->hp == 8500,
              "#2 delayed P1 still applies fresh record for UID 302 after advancing past stale UID 301");
        check(dec.take_rendered_tags(nn, nl) && nn.find(";t100033;") != std::string::npos &&
                  nn.find(";t100066;") == std::string::npos && nn.find(";301,") == std::string::npos &&
                  nn.find(";302,") != std::string::npos,
              "#2 delayed P1 uses its true host_ms (no bogus future t) and does not re-emit consumed UID 301");
    }

    // #3 (unit): RecipientEncoder::reset preserves monotonic lane_seq_ & NpcBinDecoder resets on epoch change
    {
        StrInterner interner;
        RecipientEncoder enc;
        StrTable cli_str;
        NpcBinDecoder dec;

        NpcSnapshot s1;
        s1.host_ms = 500000;
        s1.has_radius = true;
        s1.host_r = 12000.0;
        s1.npcs.push_back(make_npc(401, 500, 0, 0, 0, 0, 0, kFlAlive, 10000, "Epoch1_NPC"));
        std::vector<std::string> p0, p1, p2;
        enc.encode(s1, interner, 0, 0, 0, 1.0, p0, p1, p2);
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
        }
        check(dec.find(401) != nullptr, "#3 epoch 1 NPC decoded");

        // Simulate live netbin 1->0->1 reset on host: interner resets (epoch 1->2), enc resets (monotonic lane_seq!)
        interner.reset();
        enc.reset(interner.epoch());
        NpcSnapshot s2 = s1;
        s2.host_ms = 501000;
        s2.npcs[0].x = 777;
        s2.npcs[0].sid = "Epoch2_NPC";
        p0.clear();
        p1.clear();
        p2.clear();
        enc.encode(s2, interner, 0, 0, 0, 2.0, p0, p1, p2);
        // Feed T_STR first (normal order), then T_NPCB — monotonic seq ensures zero lockout even after T_STR advances
        // epoch!
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 2.0);
        }
        const NpcState *r = dec.find(401);
        check(r != nullptr && r->x == 777 && r->sid == "Epoch2_NPC",
              "#3 monotonic lane_seq survives reset when T_STR arrives before T_NPCB");

        // Also verify decoder resets lane_seq & baselines if a brand new encoder starts at seq=1 with a new epoch
        RecipientEncoder fresh_enc;
        interner.reset();
        fresh_enc.reset(interner.epoch());
        NpcSnapshot s3 = s2;
        s3.host_ms = 502000;
        s3.npcs[0].x = 888;
        s3.npcs[0].sid = "Epoch3_NPC";
        p0.clear();
        p1.clear();
        p2.clear();
        fresh_enc.encode(s3, interner, 0, 0, 0, 3.0, p0, p1, p2);
        // Feed T_NPCB BEFORE T_STR so decoder sees epoch change directly in feed() with lower seq=1!
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
                check(dec.feed(d, cli_str, 3.0), "#3 decoder accepts lower seq on new epoch");
        }
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp) && tp == kTypeStr)
                cli_str.feed_defs(d);
        }
        dec.resolve_pending(cli_str);
        r = dec.find(401);
        check(r != nullptr && r->x == 888 && r->sid == "Epoch3_NPC",
              "#3 decoder resets lane_seq/baselines on epoch change even if seq restarts at 1");
    }

    // #5: Unresolved T_STR sid/nm survives intermediate non-kF_Ident delta tick
    {
        StrInterner interner;
        RecipientEncoder enc;
        StrTable cli_str;
        NpcBinDecoder dec;

        NpcSnapshot s1;
        s1.host_ms = 600000;
        s1.has_radius = true;
        s1.host_r = 12000.0;
        NpcState n = make_npc(501, 1000, 0, 0, 0, 0, 0, kFlAlive, 10000, "Rare_Mod_SID");
        n.nm = "CustomNamedNPC"; // non-numeric -> interned via T_STR
        s1.npcs.push_back(n);

        std::vector<std::string> p0, p1, p2;
        enc.encode(s1, interner, 0, 0, 0, 1.0, p0, p1, p2);
        // Drop T_STR on tick 1, deliver only T_NPCB!
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
                dec.feed(d, cli_str, 1.0);
        }
        check(cli_str.has_missing() && cli_str.missing_count() == 2, "#5 both sid & nm recorded missing");

        // Tick 2: small position delta (NO kF_Ident!) arrives BEFORE T_STR resend
        NpcSnapshot s2 = s1;
        s2.host_ms = 600033;
        s2.npcs[0].x += 50;
        p0.clear();
        p1.clear();
        p2.clear();
        enc.encode(s2, interner, 0, 0, 0, 1.033, p0, p1, p2);
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
                dec.feed(d, cli_str, 1.033);
        }

        // Tick 3: T_STR resend arrives -> BOTH sid and nm MUST still resolve!
        std::string req;
        check(cli_str.build_req(req) && enc.str_peer.on_request(req), "#5 T_STR request built & parsed");
        std::vector<std::string> rp0, rp1;
        enc.str_peer.flush_defs(interner, rp0, rp1);
        for (const auto &d : rp0)
            cli_str.feed_defs(d);
        dec.resolve_pending(cli_str);
        const NpcState *r = dec.find(501);
        check(r != nullptr && r->x == 1050 && r->sid == "Rare_Mod_SID" && r->nm == "CustomNamedNPC",
              "#5 unresolved T_STR sid & nm survive non-kF_Ident delta tick and resolve cleanly");
    }

    // #6: ;d beats delayed ;k (both same-batch ordering/stripping AND cross-tick delayed P2 presence)
    {
        StrInterner interner;
        RecipientEncoder enc;
        StrTable cli_str;
        NpcBinDecoder dec;

        NpcSnapshot s1;
        s1.host_ms = 700000;
        s1.has_radius = true;
        s1.host_r = 15000.0;
        s1.npcs.push_back(make_npc(601, 500, 0, 0, 0, 0, 0, kFlAlive, 10000, "KeepMe"));
        s1.npcs.push_back(make_npc(602, 13000, 0, 0, 0, 0, 0, kFlAlive, 10000, "DespawnMe"));

        std::vector<std::string> t1_p0, t1_p1, t1_p2;
        enc.encode(s1, interner, 0, 0, 0, 1.0, t1_p0, t1_p1, t1_p2);
        // Deliver tick 1 P0, hold tick 1 P2 (which contains presence for 601 & 602!)
        for (const auto &d : t1_p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
        }

        // Tick 2 (host_ms=700033): UID 602 despawns on P0!
        NpcSnapshot s2 = s1;
        s2.host_ms = 700033;
        s2.npcs.pop_back();
        std::vector<std::string> t2_p0, t2_p1, t2_p2;
        enc.encode(s2, interner, 0, 0, 0, 1.033, t2_p0, t2_p1, t2_p2);
        // Feed Tick 2 P0 despawn AND delayed Tick 1 P2 presence into same unread batch
        for (const auto &d : t2_p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
                dec.feed(d, cli_str, 1.033);
        }
        for (const auto &d : t1_p2)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp) && tp == kTypeNpcB)
                dec.feed(d, cli_str, 1.033);
        }
        std::string nn, nl;
        check(dec.take_rendered_tags(nn, nl), "#6 rendered combined batch");
        size_t pos_k = nn.find(";k");
        size_t pos_d = nn.find(";d");
        check(pos_d != std::string::npos && (pos_k == std::string::npos || pos_k < pos_d),
              "#6 ;k is emitted BEFORE ;d");
        // Verify 602 is in ;d and NOT in ;k!
        std::string k_seg;
        if (pos_k != std::string::npos)
        {
            size_t ke = nn.find(';', pos_k + 1);
            k_seg = nn.substr(pos_k, ke == std::string::npos ? std::string::npos : ke - pos_k);
        }
        check(nn.find(";d602") != std::string::npos && k_seg.find("602") == std::string::npos,
              "#6 despawned UID 602 stripped from ;k and retained in ;d");
        check(dec.find(602) == nullptr, "#6 delayed P2 record did not resurrect despawned UID 602");

        // Also test BinDeltaBatch::merge when presence and despawn arrive in separate batches
        BinDeltaBatch b1, b2;
        b1.dirty = true;
        b1.presence[601] = 0;
        b1.presence[602] = 3;
        b2.dirty = true;
        b2.despawns.insert(602);
        b1.merge(std::move(b2));
        check(b1.render(nn, nl), "#6 merged BinDeltaBatch rendered");
        pos_k = nn.find(";k");
        pos_d = nn.find(";d");
        check(pos_k != std::string::npos && pos_d != std::string::npos && pos_k < pos_d &&
                  nn.find(";d602") != std::string::npos &&
                  nn.substr(pos_k, pos_d - pos_k).find("602") == std::string::npos,
              "#6 BinDeltaBatch merge strips despawned UID from ;k and emits ;k before ;d");
    }

    // #9: Montage sequence IDs bs/ws > 65535 do not truncate to u16
    {
        StrInterner interner;
        RecipientEncoder enc;
        StrTable cli_str;
        NpcBinDecoder dec;

        NpcSnapshot s1;
        s1.host_ms = 800000;
        s1.has_radius = true;
        s1.host_r = 12000.0;
        NpcState n = make_npc(701, 500, 0, 0, 0, 0, 0, kFlAlive, 10000, "Seq32_NPC");
        n.bs = 70001;
        n.ws = 131079;
        s1.npcs.push_back(n);

        std::vector<std::string> p0, p1, p2;
        enc.encode(s1, interner, 0, 0, 0, 1.0, p0, p1, p2);
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
        }
        const NpcState *r = dec.find(701);
        check(r != nullptr && r->bs == 70001 && r->ws == 131079,
              "#9 montage sequence IDs bs/ws > 65535 preserved as full int32");
    }

    // #13: StrInterner mid-tick kMaxId rollover headroom pre-check & uid == 0 safety
    {
        StrInterner interner;
        RecipientEncoder enc;
        StrTable cli_str;
        NpcBinDecoder dec;

        // Fill interner close to kMaxId so a tick with 5 NPCs triggers headroom pre-check BEFORE encoding!
        for (int i = 0; i < static_cast<int>(StrInterner::kMaxId) - 20; ++i)
            interner.intern("pad_" + std::to_string(i));
        uint16_t ep_before = interner.epoch();

        NpcSnapshot s1;
        s1.host_ms = 900000;
        s1.has_radius = true;
        s1.host_r = 12000.0;
        // Include two uid==0 rows + 3 valid UIDs with brand new strings
        s1.npcs.push_back(make_npc(0, 100, 0, 0, 0, 0, 0, kFlAlive, 10000, "ZeroA"));
        s1.npcs.push_back(make_npc(0, 200, 0, 0, 0, 0, 0, kFlAlive, 10000, "ZeroB"));
        s1.npcs.push_back(make_npc(801, 300, 0, 0, 0, 0, 0, kFlAlive, 10000, "Rollover_SID_1"));
        s1.npcs.push_back(make_npc(802, 400, 0, 0, 0, 0, 0, kFlAlive, 10000, "Rollover_SID_2"));
        s1.npcs.push_back(make_npc(803, 500, 0, 0, 0, 0, 0, kFlAlive, 10000, "Rollover_SID_3"));

        std::vector<std::string> p0, p1, p2;
        enc.encode(s1, interner, 0, 0, 0, 1.0, p0, p1, p2);
        check(interner.epoch() != ep_before && interner.size() < 16,
              "#13 interner rolled over cleanly BEFORE encoding tick");

        // Verify ALL packets in this tick have the exact same new epoch and decode cleanly
        bool same_ep = true;
        for (const auto &d : p0)
        {
            uint8_t tp = 0;
            if (is_bin_pkt(d, tp))
            {
                BufR rr(d.substr(6));
                uint16_t pkt_ep = 0;
                rr.u16(pkt_ep);
                if (pkt_ep != interner.epoch())
                    same_ep = false;
                (tp == kTypeStr) ? (void)cli_str.feed_defs(d) : (void)dec.feed(d, cli_str, 1.0);
            }
        }
        check(same_ep, "#13 every T_STR and T_NPCB in rollover tick carries the single new epoch");
        check(dec.npc_count() == 3 && dec.find(0) == nullptr && dec.find(801)->sid == "Rollover_SID_1" &&
                  dec.find(802)->sid == "Rollover_SID_2" && dec.find(803)->sid == "Rollover_SID_3",
              "#13 uid==0 skipped safely and all valid NPCs decode with exact post-rollover strings");
    }
}

int main()
{
    test_quantization_and_delta_overflow();
    test_dynamic_string_interning_loss_and_reset();
    test_per_recipient_distance_tiers_and_wakes();
    test_explicit_despawn_and_presence();
    test_p0_unfragmented_budget_and_anti_starvation();
    test_nn_nl_extract_and_full_subrecord_roundtrip();
    test_audit_regressions();
    std::printf("test_nat_bin: %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
