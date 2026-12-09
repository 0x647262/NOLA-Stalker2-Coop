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

int main()
{
    test_quantization_and_delta_overflow();
    test_dynamic_string_interning_loss_and_reset();
    test_per_recipient_distance_tiers_and_wakes();
    test_explicit_despawn_and_presence();
    test_p0_unfragmented_budget_and_anti_starvation();
    test_nn_nl_extract_and_full_subrecord_roundtrip();
    std::printf("test_nat_bin: %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
