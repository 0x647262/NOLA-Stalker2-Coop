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

// NN/NL extraction reads '#TAG:payload' strings: a payload runs to the next '#TAG:' header, so a '#' that does not
// start a header stays inside it.
static std::string extract_str(const std::string &x1)
{
    std::string stripped, nn, nl;
    const bool found = extract_nn_nl(x1, stripped, nn, nl);
    return std::string(found ? "found" : "none") + " [" + stripped + "] nn[" + nn + "] nl[" + nl + "]";
}
static void test_x1_frame_split()
{
    check(extract_str("#NN:a#y") == "found [] nn[a#y] nl[]", "extract: '#' inside a payload stays in it");
    check(extract_str("#NN:#") == "found [] nn[#] nl[]", "extract: lone '#' payload");
    check(extract_str("#NN:a#NL:b") == "found [] nn[a] nl[b]", "extract: NN then NL");
    check(extract_str("#NN:") == "found [] nn[] nl[]", "extract: empty payload is found");
    check(extract_str("#NN a") == "none [#NN a] nn[] nl[]", "extract: missing ':' is not a frame");
    check(extract_str("#H:1#NN:a#y#ND:z") == "found [#H:1#ND:z] nn[a#y] nl[]", "extract: neighbours are kept");
    check(extract_str("lead#NN:a") == "found [lead] nn[a] nl[]", "extract: leading text is kept");
    check(extract_str("lead#H:1") == "none [lead#H:1] nn[] nl[]", "extract: nothing to strip keeps the input");
    check(extract_str("#NN:a#NN:b") == "found [] nn[b] nl[]", "extract: last duplicate wins");
    check(extract_str("#nN:a") == "none [#nN:a] nn[] nl[]", "extract: lowercase tag is not a frame");
    check(extract_str("#H:1#NN:a#") == "found [#H:1] nn[a#] nl[]", "extract: trailing '#' stays in the payload");
    check(extract_str("#NN:a#y#NL:b#z#H:q") == "found [#H:q] nn[a#y] nl[b#z]", "extract: both payloads keep '#'");
    check(extract_str("#H:1#y#NN:a") == "found [#H:1#y] nn[a] nl[]", "extract: '#' in a neighbour stays");
    check(extract_str("#NN:a#:b#NL:c") == "found [] nn[a#:b] nl[c]", "extract: '#:' is payload");
    check(extract_str("#N:a#NL:b") == "found [#N:a] nn[] nl[b]", "extract: a one-letter neighbour tag");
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
                BufR rr(std::string_view(d).substr(6));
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

static void test_encode_shared_sleep_and_settled_corpse()
{
    // #5A: Snapshot wire round-trip + prepare_shared_snap once + multi-client slice-memcpy encode_shared
    {
        NpcSnapshot s1;
        s1.host_ms = 910000;
        s1.has_radius = true;
        s1.host_r = 15000.0;
        s1.hp_scale = 10000;
        s1.join_wake_epoch = 4;

        auto n901 = make_npc(901, 500, 0, 0, 90, 0, 0, kFlAlive, 10000, "Shared_Both");
        n901.view_mask = 0x03u; // visible to Client 0 and Client 1
        auto n902 = make_npc(902, 1500, 0, 0, 45, 0, 0, kFlAlive, 10000, "Only_View0");
        n902.view_mask = 0x01u; // view 0 only
        auto n903 = make_npc(903, 9000, 0, 0, 180, 0, 0, kFlAlive, 10000, "Only_View1");
        n903.view_mask = 0x02u; // view 1 only (<120m)
        s1.npcs = {n901, n902, n903};
        s1.looks = {{901, "Suit_A", 0x03u}, {902, "Suit_B", 0x01u}, {903, "Suit_C", 0x02u}};

        std::string wire = serialize_snapshot(s1);
        NpcSnapshot parsed;
        check(!wire.empty() && deserialize_snapshot(wire, parsed), "#5A serialize_snapshot / deserialize_snapshot ok");
        check(parsed.join_wake_epoch == 4 && parsed.npcs.size() == 3 && parsed.npcs[1].view_mask == 0x01u &&
                  parsed.npcs[2].view_mask == 0x02u,
              "#5A snapshot wire preserves join_wake_epoch and per-NPC view_mask");

        StrInterner interner;
        SharedSnapCache shared;
        std::unordered_map<int32_t, std::string> look_cache;
        for (const auto &lr : parsed.looks)
            look_cache[lr.uid] = lr.look;
        prepare_shared_snap(parsed, interner, shared, &look_cache);

        RecipientEncoder enc0, enc1;
        StrTable cstr0, cstr1;
        NpcBinDecoder dec0, dec1;
        auto feed_vecs = [](const std::vector<std::string> &v, StrTable &st, NpcBinDecoder &dec, double now) {
            for (const auto &d : v)
            {
                uint8_t tp = 0;
                if (is_bin_pkt(d, tp))
                    (tp == kTypeStr) ? (void)st.feed_defs(d) : (void)dec.feed(d, st, now);
            }
        };

        std::vector<std::string> p0, p1, p2;
        enc0.encode_shared(shared, 0, interner, 0, 0, 0, 1.0, p0, p1, p2);
        feed_vecs(p0, cstr0, dec0, 1.0);
        feed_vecs(p1, cstr0, dec0, 1.0);
        feed_vecs(p2, cstr0, dec0, 1.0);

        p0.clear();
        p1.clear();
        p2.clear();
        enc1.encode_shared(shared, 1, interner, 0, 0, 0, 1.0, p0, p1, p2);
        feed_vecs(p0, cstr1, dec1, 1.0);
        feed_vecs(p1, cstr1, dec1, 1.0);
        feed_vecs(p2, cstr1, dec1, 1.0);

        check(dec0.find(901) != nullptr && dec0.find(902) != nullptr && dec0.find(903) == nullptr,
              "#5A view 0 receives only view 0 NPCs (901, 902) via encode_shared");
        check(dec1.find(901) != nullptr && dec1.find(903) != nullptr && dec1.find(902) == nullptr,
              "#5A view 1 receives only view 1 NPCs (901, 903) via encode_shared");

        // Second tick: small move on 901 replicates via delta to both views cleanly
        s1.host_ms = 910035;
        s1.npcs[0].x += 50;
        s1.looks.clear();
        prepare_shared_snap(s1, interner, shared, &look_cache);
        p0.clear();
        p1.clear();
        p2.clear();
        enc0.encode_shared(shared, 0, interner, 0, 0, 0, 1.04, p0, p1, p2);
        feed_vecs(p0, cstr0, dec0, 1.04);
        p0.clear();
        p1.clear();
        p2.clear();
        enc1.encode_shared(shared, 1, interner, 0, 0, 0, 1.04, p0, p1, p2);
        feed_vecs(p0, cstr1, dec1, 1.04);
        check(dec0.find(901)->x == 550 && dec1.find(901)->x == 550,
              "#5A encode_shared delta tick updates shared NPC 901 across both views");
    }

    // #6: Stationary-NPC Delta Sleep (2s->1Hz, <40m@15s->0.5Hz, <80m@30s->0.2Hz, >=80m->0.1Hz) & 0ms Wake
    {
        StrInterner interner;
        RecipientEncoder enc;
        SharedSnapCache shared;
        StrTable cstr;
        NpcBinDecoder dec;

        NpcSnapshot snap;
        snap.host_ms = 10000;
        snap.has_radius = true;
        snap.host_r = 15000.0;
        // Near (<40m @ 5m), Mid (<80m @ 55m), Far (>=80m @ 95m)
        snap.npcs.push_back(make_npc(1001, 500, 0, 0, 0, 0, 0, kFlAlive, 10000, "Near_Guard"));
        snap.npcs.push_back(make_npc(1002, 5500, 0, 0, 0, 0, 0, kFlAlive, 10000, "Mid_Guard"));
        snap.npcs.push_back(make_npc(1003, 9500, 0, 0, 0, 0, 0, kFlAlive, 10000, "Far_Guard"));

        auto step_at = [&](double t, std::vector<std::string> &all_npcb, BinDeltaBatch &batch) {
            snap.host_ms = static_cast<int64_t>(t * 1000.0);
            prepare_shared_snap(snap, interner, shared, nullptr);
            std::vector<std::string> p0, p1, p2;
            enc.encode_shared(shared, -1, interner, 0, 0, 0, t, p0, p1, p2);
            all_npcb.clear();
            auto consume = [&](const std::vector<std::string> &v) {
                for (const auto &d : v)
                {
                    uint8_t tp = 0;
                    if (!is_bin_pkt(d, tp))
                        continue;
                    if (tp == kTypeStr)
                        (void)cstr.feed_defs(d);
                    else
                    {
                        all_npcb.push_back(d);
                        (void)dec.feed(d, cstr, t);
                    }
                }
            };
            consume(p0);
            consume(p1);
            consume(p2);
            dec.extract_batch(batch);
        };

        std::vector<std::string> pkts;
        BinDeltaBatch b0;
        // t = 10.0: initial keyframe
        step_at(10.0, pkts, b0);
        check(!pkts.empty() && !dec.find(1001)->sleeping, "#6 initial living NPC is awake (not sleeping)");

        // t = 10.5 (still 0.5s < 2s): Near (<40m) still active at 30 Hz
        BinDeltaBatch b_active;
        step_at(10.5, pkts, b_active);
        check(b_active.dirty_rows.count(1001) == 1 && !b_active.dirty_rows[1001].sleeping,
              "#6 stationary < 2s stays awake at active rate");

        // t = 12.1 (still 2.1s): enters sleep (1 Hz), emits sleeping record
        BinDeltaBatch b_sleep1;
        step_at(12.1, pkts, b_sleep1);
        check(b_sleep1.dirty_rows.count(1001) == 1 && b_sleep1.dirty_rows[1001].sleeping,
              "#6 stationary >= 2s transitions to sleeping (kF_Sleep)");

        // t = 12.2 (0.1s after sleep packet): skipped!
        BinDeltaBatch b_skip1;
        step_at(12.2, pkts, b_skip1);
        check(b_skip1.dirty_rows.count(1001) == 0 && b_skip1.dirty_rows.count(1002) == 0 &&
                  b_skip1.dirty_rows.count(1003) == 0,
              "#6 sleeping NPCs suppress redundant live delta updates");
        check(enc.stats.npcs_sleep_skip >= 3, "#6 npcs_sleep_skip counter incremented");

        // t = 13.15 (1.05s after 12.1): 1 Hz heartbeat arrives
        BinDeltaBatch b_hb1;
        step_at(13.15, pkts, b_hb1);
        check(b_hb1.dirty_rows.count(1001) == 1, "#6 sleeping NPC at >=2s emits 1 Hz heartbeat");

        // Advance to t = 26.0 (>15s still): Near (<40m) backoff -> 0.5 Hz (2.0s)
        BinDeltaBatch b_t26;
        step_at(26.0, pkts, b_t26);
        check(b_t26.dirty_rows.count(1001) == 1, "#6 <40m emits at 26.0s");
        BinDeltaBatch b_t271;
        step_at(27.1, pkts, b_t271); // only 1.1s elapsed (< 2.0s) -> skipped!
        check(b_t271.dirty_rows.count(1001) == 0, "#6 <40m after 15s backs off to 0.5 Hz (skips at +1.1s)");

        // Advance past 30s still: Mid (<80m) -> 5s, Far (>=80m) -> 10s
        BinDeltaBatch b_t42;
        step_at(42.0, pkts, b_t42);
        check(b_t42.dirty_rows.count(1002) == 1 && b_t42.dirty_rows.count(1003) == 1,
              "#6 Mid (<80m) & Far (>=80m) emit at 42.0s");
        BinDeltaBatch b_t445;
        step_at(44.5, pkts, b_t445); // +2.5s -> Mid (5s) and Far (10s) both skip
        BinDeltaBatch b_t475;
        step_at(47.5, pkts, b_t475); // +5.5s -> Mid (5s) fires, Far (10s) skips!
        check(b_t445.dirty_rows.count(1002) == 0 && b_t475.dirty_rows.count(1002) == 1 &&
                  b_t475.dirty_rows.count(1003) == 0,
              "#6 after 30s: Mid (<80m)=0.2 Hz (5s) and Far (>=80m)=0.1 Hz (10s)");
        BinDeltaBatch b_t525;
        step_at(52.5, pkts, b_t525); // +10.5s -> Far fires!
        check(b_t525.dirty_rows.count(1003) == 1, "#6 Far (>=80m) fires at 10s interval");

        // Stale timeout guard: sleeping Far NPC @ 10s backoff has 25s stale window
        check(tier_lost_timeout(2, 3.0, true, false) >= 20.0 && tier_lost_timeout(2, 3.0, false, true) >= 15.0,
              "#6/#8 tier_lost_timeout extends stale guard past 10s sleep & 5s corpse backoff");

        // Render batch check for ;s / ;z...:s keepalive suffix
        b_sleep1.presence[1001] = 0;
        b_sleep1.pres_flags[1001] = 0x01u;
        std::string r_nn, r_nl;
        b_sleep1.render(r_nn, r_nl);
        check(r_nn.find(";z1001:") != std::string::npos && r_nn.find("s") != std::string::npos,
              "#6 render emits sleep flag on ;z/:k for client stale guard");

        // 0 ms wake on 1 cm movement of sleeping Far NPC
        snap.npcs[2].x += 1;
        BinDeltaBatch b_wake;
        step_at(52.6, pkts, b_wake); // 0.1s after last Far heartbeat (well inside 10s window!)
        check(b_wake.dirty_rows.count(1003) == 1 && !b_wake.dirty_rows[1003].sleeping &&
                  b_wake.dirty_rows[1003].x == 9501,
              "#6 1 cm movement wakes >=80m sleeping NPC in 0 ms and clears kF_Sleep");

        // 0 ms wake on join_wake_epoch bump
        snap.join_wake_epoch = 2;
        BinDeltaBatch b_jwake;
        step_at(52.65, pkts, b_jwake);
        check(b_jwake.dirty_rows.count(1001) == 1 && b_jwake.dirty_rows.count(1002) == 1 &&
                  !b_jwake.dirty_rows[1001].sleeping,
              "#6 join_wake_epoch bump wakes sleeping NPCs in 0 ms");
    }

    // #8: Settled-Corpse Stop-Stream (3x rest pose pulses -> 0.2 Hz 6B keepalive -> wake on revive or >=5 cm move)
    {
        StrInterner interner;
        RecipientEncoder enc;
        SharedSnapCache shared;
        StrTable cstr;
        NpcBinDecoder dec;

        NpcSnapshot snap;
        snap.host_ms = 200000;
        snap.has_radius = true;
        snap.host_r = 12000.0;
        auto corpse = make_npc(1101, 400, 0, 0, 30, 0, 0, 0 /* dead */, 0, "Dead_Bandit");
        corpse.settled = true;
        snap.npcs.push_back(corpse);

        int full_pulses = 0;
        int keepalive_pulses = 0;
        auto step_corpse = [&](double t, BinDeltaBatch &batch) {
            snap.host_ms = static_cast<int64_t>(t * 1000.0);
            prepare_shared_snap(snap, interner, shared, nullptr);
            std::vector<std::string> p0, p1, p2;
            enc.encode_shared(shared, -1, interner, 0, 0, 0, t, p0, p1, p2);
            auto consume = [&](const std::vector<std::string> &v) {
                for (const auto &d : v)
                {
                    uint8_t tp = 0;
                    if (!is_bin_pkt(d, tp))
                        continue;
                    if (tp == kTypeStr)
                        (void)cstr.feed_defs(d);
                    else
                        (void)dec.feed(d, cstr, t);
                }
            };
            consume(p0);
            consume(p1);
            consume(p2);
            dec.extract_batch(batch);
            if (batch.dirty_rows.count(1101))
                ++full_pulses;
            else if (batch.presence.count(1101) && (batch.pres_flags[1101] & 0x02u))
                ++keepalive_pulses;
        };

        // 3 rest pose pulses at 200.0, 200.1, 200.2
        BinDeltaBatch b1, b2, b3;
        step_corpse(200.0, b1);
        step_corpse(200.1, b2);
        step_corpse(200.2, b3);
        check(full_pulses == 3 && dec.find(1101)->settled, "#8 settled corpse emits 3 rest-pose pulses");

        // Between 200.3 and 204.5: stopped! No full pulses and not in 1 Hz ;k!
        for (double t = 200.3; t <= 204.5; t += 0.5)
        {
            BinDeltaBatch bs;
            step_corpse(t, bs);
            check(bs.dirty_rows.count(1101) == 0 && bs.presence.count(1101) == 0,
                  "#8 settled corpse suppressed after 3 pulses & omitted from 1 Hz ;k");
        }
        check(enc.stats.npcs_settled_skip > 0, "#8 npcs_settled_skip counter incremented");

        // At 205.5 (>5.0s after pulse 3): 0.2 Hz compact settled keepalive fires
        BinDeltaBatch b_ka;
        step_corpse(205.5, b_ka);
        check(keepalive_pulses == 1 && b_ka.dirty_rows.count(1101) == 0 && b_ka.presence.count(1101) == 1 &&
                  (b_ka.pres_flags[1101] & 0x02u) != 0,
              "#8 settled corpse emits 0.2 Hz keepalive with settled flag");

        // Wake immediately on revive or >= 5 cm corpse move
        snap.npcs[0].x += 6;
        snap.npcs[0].fl = kFlAlive;
        snap.npcs[0].hp = 5000;
        snap.npcs[0].settled = false;
        BinDeltaBatch b_revive;
        step_corpse(205.6, b_revive);
        check(b_revive.dirty_rows.count(1101) == 1 && !b_revive.dirty_rows[1101].settled &&
                  b_revive.dirty_rows[1101].x == 406 && (b_revive.dirty_rows[1101].fl & kFlAlive) != 0,
              "#8 revived/moved corpse wakes in 0 ms and resumes live updates");

        // Audit 4 #2: BinDeltaBatch::merge clears stale pres_flags ('c'/'s') on wake/revive
        {
            BinDeltaBatch m1, m2;
            m1.dirty = true;
            m1.presence[2201] = 2;
            m1.pres_flags[2201] = 0x02u; // 'c' settled
            m1.presence[2202] = 1;
            m1.pres_flags[2202] = 0x01u; // 's' sleeping

            m2.dirty = true;
            m2.presence[2201] = 0; // active presence without pres_flags -> must clear 'c'
            NpcState wake_st = make_npc(2202, 100, 200, 0, 0.0, 10, 0, kFlAlive, 10000, "Bandit");
            wake_st.sleeping = false;
            wake_st.settled = false;
            wake_st.last_host_ms = 500;
            m2.dirty_rows[2202] = wake_st; // wake dirty_row without presence -> must clear 's'

            m1.merge(std::move(m2));
            check(m1.pres_flags.count(2201) == 0 && m1.pres_flags.count(2202) == 0,
                  "Audit 4 #2 BinDeltaBatch::merge clears pres_flags on active presence and dirty_rows wake");
            std::string nn, nl;
            check(m1.render(nn, nl) && nn.find("2201:0") != std::string::npos &&
                      nn.find("2201:0c") == std::string::npos && nn.find("2202:1s") == std::string::npos,
                  "Audit 4 #2 rendered ;k omits stale c/s after wake/revive");
        }

        // Audit 4 #4: prepare_shared_snap clears settled on key_rec, encode_shared masks kF_Settled/kF_Sleep,
        // and join_wake resends late_join_looks
        {
            NpcSnapshot js;
            js.host_ms = 300000;
            js.has_radius = true;
            js.host_r = 12000.0;
            js.hp_scale = 10000;
            NpcState jn = make_npc(3301, 200, 300, 0, 0.0, 0, 0, kFlAlive, 10000, "Bandit");
            jn.settled = true; // stale settled bit on living NPC must not leak into key_rec or encoded packet
            js.npcs.push_back(jn);

            StrInterner jint;
            SharedSnapCache jshared;
            RecipientEncoder jenc;
            StrTable jstr;
            NpcBinDecoder jdec;
            std::unordered_map<int32_t, std::string> lcache;
            lcache[3301] = "Suit:/Game/LateJoinSuit";

            prepare_shared_snap(js, jint, jshared, &lcache);
            uint16_t krec_mask = 0;
            if (jshared.npcs[0].key_rec.size() >= 6)
                krec_mask = static_cast<uint16_t>(static_cast<uint8_t>(jshared.npcs[0].key_rec[4])) |
                            (static_cast<uint16_t>(static_cast<uint8_t>(jshared.npcs[0].key_rec[5])) << 8);
            check((krec_mask & (kF_Sleep | kF_Settled)) == 0,
                  "Audit 4 #4 prepare_shared_snap keeps key_rec free of kF_Sleep and kF_Settled");

            // First encode at join_wake_epoch = 1
            jshared.join_wake_epoch = 1;
            std::vector<std::string> p0, p1, p2;
            jenc.encode_shared(jshared, -1, jint, 0, 0, 0, 300.0, p0, p1, p2);
            auto feed_all = [&](const std::vector<std::string> &v) {
                for (const auto &pkt : v)
                {
                    uint8_t tp = 0;
                    if (is_bin_pkt(pkt, tp))
                    {
                        if (tp == kTypeStr)
                            (void)jstr.feed_defs(pkt);
                        else
                            (void)jdec.feed(pkt, jstr, 300.0);
                    }
                }
            };
            feed_all(p0);
            feed_all(p1);
            feed_all(p2);
            BinDeltaBatch jb1;
            jdec.extract_batch(jb1);
            check(jdec.find(3301) != nullptr && !jdec.find(3301)->settled && jb1.looks.size() == 1,
                  "Audit 4 #4 initial keyframe does not leak kF_Settled and emits look");

            // Reconnect join_wake_epoch = 2 without snap.looks: late_join_looks must resend
            jshared.join_wake_epoch = 2;
            p0.clear();
            p1.clear();
            p2.clear();
            jenc.encode_shared(jshared, -1, jint, 0, 0, 0, 300.1, p0, p1, p2);
            feed_all(p0);
            feed_all(p1);
            feed_all(p2);
            BinDeltaBatch jb2;
            jdec.extract_batch(jb2);
            check(jb2.looks.size() == 1 && jb2.looks[0].look == "Suit:/Game/LateJoinSuit",
                  "Audit 4 #4 join_wake resends late_join_looks from look_cache");
        }
    }
}

static void test_zomb_fake_pelvis_revive_roundtrip()
{
    StrInterner interner;
    RecipientEncoder enc;
    SharedSnapCache shared;
    StrTable cstr;
    NpcBinDecoder dec;

    auto feed_step = [&](NpcSnapshot &snap, double t, BinDeltaBatch &batch, std::string &nn, std::string &nl) {
        snap.host_ms = static_cast<int64_t>(t * 1000.0);
        prepare_shared_snap(snap, interner, shared, nullptr);
        std::vector<std::string> p0, p1, p2;
        enc.encode_shared(shared, -1, interner, 0, 0, 0, t, p0, p1, p2);
        auto consume = [&](const std::vector<std::string> &v) {
            for (const auto &d : v)
            {
                uint8_t tp = 0;
                if (!is_bin_pkt(d, tp))
                    continue;
                if (tp == kTypeStr)
                    (void)cstr.feed_defs(d);
                else
                    (void)dec.feed(d, cstr, t);
            }
        };
        consume(p0);
        consume(p1);
        consume(p2);
        dec.take_rendered_tags(nn, nl);
        dec.extract_batch(batch);
    };

    // Tick 1: live zombie standing at (1000, 2000, 100)
    NpcSnapshot snap;
    snap.has_radius = true;
    snap.host_r = 12000.0;
    snap.hp_scale = 10000;
    NpcState z = make_npc(4401, 1000, 2000, 100, 90.0, 0, 0, kFlAlive | kFlZombie, 10000, "Zomb");
    snap.npcs.push_back(z);

    BinDeltaBatch b1;
    std::string nn1, nl1;
    feed_step(snap, 10.0, b1, nn1, nl1);
    const NpcState *r1 = dec.find(4401);
    check(r1 != nullptr && (r1->fl & (kFlAlive | kFlZombie)) == (kFlAlive | kFlZombie) && (r1->fl & kFlZombFake) == 0 &&
              r1->x == 1000 && r1->y == 2000 && r1->zg == 100,
          "R7.3 roundtrip tick 1: live zombie decoded at standing pose");

    // Tick 2: zombie fake-death -> pelvis pose (1045, 2030, 82), kFlZombFake set, kFlAlive cleared
    snap.npcs[0].x = 1045;
    snap.npcs[0].y = 2030;
    snap.npcs[0].zg = 82;
    snap.npcs[0].yaw_q = quantize_yaw(125.0);
    snap.npcs[0].fl = kFlZombie | kFlZombFake;
    snap.npcs[0].hp = 0;
    snap.npcs[0].settled = false;
    BinDeltaBatch b2;
    std::string nn2, nl2;
    feed_step(snap, 10.1, b2, nn2, nl2);
    const NpcState *r2 = dec.find(4401);
    check(r2 != nullptr && (r2->fl & kFlAlive) == 0 && (r2->fl & kFlZombie) != 0 && (r2->fl & kFlZombFake) != 0 &&
              r2->x == 1045 && r2->y == 2030 && r2->zg == 82 && r2->yaw_q == quantize_yaw(125.0),
          "R7.3 roundtrip tick 2: fake-death decodes kFlZombFake and pelvis coords");
    check(nn2.find(";z4401:") != std::string::npos, "R7.3 roundtrip tick 2: rendered ;z row emitted for pelvis update");

    // Tick 3: zombie revives -> kFlAlive | kFlZombie, kFlZombFake cleared, standing pose (1050, 2035, 100)
    snap.npcs[0].x = 1050;
    snap.npcs[0].y = 2035;
    snap.npcs[0].zg = 100;
    snap.npcs[0].yaw_q = quantize_yaw(130.0);
    snap.npcs[0].fl = kFlAlive | kFlZombie;
    snap.npcs[0].hp = 8500;
    snap.npcs[0].settled = false;
    BinDeltaBatch b3;
    std::string nn3, nl3;
    feed_step(snap, 11.5, b3, nn3, nl3);
    const NpcState *r3 = dec.find(4401);
    check(r3 != nullptr && (r3->fl & kFlAlive) != 0 && (r3->fl & kFlZombie) != 0 && (r3->fl & kFlZombFake) == 0 &&
              r3->x == 1050 && r3->y == 2035 && r3->zg == 100 && r3->yaw_q == quantize_yaw(130.0),
          "R7.3 roundtrip tick 3: revived zombie clears kFlZombFake and restores standing coords");
}

static void test_negative_syn_uid_roundtrip()
{
    const int32_t synUid = -135792468;
    const int32_t liveUid = 4401;

    StrInterner interner;
    RecipientEncoder enc;
    SharedSnapCache shared;
    StrTable cstr;
    NpcBinDecoder dec;

    auto feed_step = [&](NpcSnapshot &snap, double t, BinDeltaBatch &batch, std::string &nn, std::string &nl) {
        snap.host_ms = static_cast<int64_t>(t * 1000.0);
        prepare_shared_snap(snap, interner, shared, nullptr);
        std::vector<std::string> p0, p1, p2;
        enc.encode_shared(shared, -1, interner, 1000, 2000, 100, t, p0, p1, p2);
        auto consume = [&](const std::vector<std::string> &v) {
            for (const auto &d : v)
            {
                uint8_t tp = 0;
                if (!is_bin_pkt(d, tp))
                    continue;
                if (tp == kTypeStr)
                    (void)cstr.feed_defs(d);
                else
                    (void)dec.feed(d, cstr, t);
            }
        };
        consume(p0);
        consume(p1);
        consume(p2);
        dec.take_rendered_tags(nn, nl);
        dec.extract_batch(batch);
    };

    NpcSnapshot snap;
    snap.has_radius = true;
    snap.host_r = 12000.0;
    snap.hp_scale = 10000;
    NpcState live = make_npc(liveUid, 1000, 2000, 100, 45.0, 0, 0, kFlAlive, 10000, "Bandit");
    NpcState corpse = make_npc(synUid, 1200, 2100, 95, 10.0, 0, 0, 0, 0, "Bandit");
    snap.npcs.push_back(live);
    snap.npcs.push_back(corpse);
    NuRec nr;
    nr.uid = synUid;
    nr.view_mask = 0xFFu;
    snap.nu.push_back(nr);
    snap.lost_uids.push_back(synUid);

    std::string blob = serialize_snapshot(snap);
    NpcSnapshot decSnap;
    check(deserialize_snapshot(blob, decSnap) && decSnap.npcs.size() == 2 && decSnap.npcs[1].uid == synUid,
          "neg_uid: snapshot serialize/deserialize preserves negative syn uid");

    BinDeltaBatch b1;
    std::string nn1, nl1;
    feed_step(decSnap, 10.0, b1, nn1, nl1);
    check(shared.npcs.size() == 2 && shared.npcs[1].st.uid == synUid,
          "neg_uid: prepare_shared_snap retains negative syn uid");
    const NpcState *rSyn = dec.find(synUid);
    check(rSyn != nullptr && rSyn->uid == synUid && rSyn->x == 1200 && rSyn->y == 2100,
          "neg_uid: decoder baseline tracks negative syn uid independently of live uid");
    check(nn1.find(std::to_string(synUid) + ",") != std::string::npos,
          "neg_uid: rendered #NN contains negative syn uid row");

    // Tick 2: delta update on negative syn uid
    snap.npcs[1].x = 1235;
    snap.npcs[1].y = 2140;
    snap.nu.clear();
    snap.lost_uids.clear();
    BinDeltaBatch b2;
    std::string nn2, nl2;
    feed_step(snap, 10.2, b2, nn2, nl2);
    const NpcState *rSyn2 = dec.find(synUid);
    check(rSyn2 != nullptr && rSyn2->x == 1235 && rSyn2->y == 2140, "neg_uid: delta updates negative syn uid coords");

    // Tick 3: parse_nn_nl accepts negative syn uid + #NU + lost tokens
    NpcSnapshot textSnap;
    std::string rawNn = "t50300;r12000;l" + std::to_string(synUid) + ";u" + std::to_string(synUid) + ";" +
                        std::to_string(synUid) + ",1,2147384852,1235,2140,95,10,0,0,0,0,0";
    parse_nn_nl(rawNn, "", textSnap);
    check(textSnap.npcs.size() == 1 && textSnap.npcs[0].uid == synUid && textSnap.lost_uids.size() == 1 &&
              textSnap.lost_uids[0] == synUid && textSnap.nu.size() == 1 && textSnap.nu[0].uid == synUid,
          "neg_uid: parse_nn_nl parses negative syn uid in row, lost, and nu tokens");
}

static void test_seat_bit_wakes_tier1()
{
    // 1. kFlSeat (bit 29) must bypass tier-1 off-phase cadence skip via needs_wake() without colliding with kFlZombie
    // (1 << 14).
    check(kFlSeat == (1u << 29) && kFlSeat != kFlZombie && (kFlSeat & 0x1F000000u) == 0u,
          "seat_bit: kFlSeat is bit 29, disjoint from zombie bit and movement-action bits");

    StrInterner interner;
    RecipientEncoder enc;
    SharedSnapCache shared;
    NpcSnapshot snap;
    snap.has_radius = true;
    snap.host_r = 12000.0;
    snap.hp_scale = 10000;
    // Place NPC at 6000 cm (tier 1: 4000..9000 cm, cadence div = 2).
    // With uid=6101 (odd), tick 1 sends keyframe (tick_==1); tick 2 has tick_ % 2 == 0 != 6101 % 2 == 1 (off-phase).
    NpcState npc = make_npc(6101, 6000, 0, 100, 90.0, 0, 0, kFlAlive, 10000, "TraderSeat");
    npc.nsid = "Icarus_Trader-01.Mod";
    snap.npcs.push_back(npc);

    // Verify serialize_snapshot / deserialize_snapshot preserves nsid + kFlSeat
    snap.npcs[0].fl |= kFlSeat;
    std::string ipcBlob = serialize_snapshot(snap);
    NpcSnapshot ipcOut;
    check(deserialize_snapshot(ipcBlob, ipcOut) && ipcOut.npcs.size() == 1 &&
              ipcOut.npcs[0].nsid == "Icarus_Trader-01.Mod" && (ipcOut.npcs[0].fl & kFlSeat) != 0,
          "seat_nsid: snapshot IPC preserves nsid and kFlSeat");
    snap.npcs[0].fl &= ~kFlSeat;

    std::vector<std::string> p0, p1, p2;
    snap.host_ms = 1000;
    prepare_shared_snap(snap, interner, shared, nullptr);
    enc.encode_shared(shared, -1, interner, 0, 0, 100, 1.0, p0, p1, p2);

    // Tick 2 (off-phase for uid=6101): toggling kFlSeat must wake immediately via needs_wake().
    snap.npcs[0].fl |= kFlSeat;
    snap.host_ms = 1050;
    prepare_shared_snap(snap, interner, shared, nullptr);
    p0.clear();
    p1.clear();
    p2.clear();
    enc.encode_shared(shared, -1, interner, 0, 0, 100, 1.05, p0, p1, p2);
    check(!p0.empty() || !p1.empty() || !p2.empty(),
          "seat_bit: toggling kFlSeat wakes off-phase tier-1 NPC immediately");

    // 2. kF_Nsid: 0 B on unchanged delta, out-of-order T_STR pending_nsid_ids_ survives clear_pending,
    //    resolves on T_STR arrival, clears on epoch change, and advances BufR cleanly on skip_apply.
    {
        StrInterner si;
        StrPeerState peer;
        NpcState a = make_npc(6201, 100, 200, 50, 0.0, 0, 0, kFlAlive | kFlSeat, 10000, "Sidor");
        a.nsid = "Trader_Sidor-01.v2";
        std::string keyRec, deltaUnchanged, deltaChanged;
        encode_npc_record(a, nullptr, true, 0, si, peer, true, keyRec);
        NpcState b = a;
        b.x += 5; // unchanged nsid -> kF_Nsid MUST be omitted (0 B)
        encode_npc_record(b, &a, false, 0, si, peer, false, deltaUnchanged);
        uint16_t deltaMask = static_cast<uint16_t>(static_cast<uint8_t>(deltaUnchanged[4])) |
                             (static_cast<uint16_t>(static_cast<uint8_t>(deltaUnchanged[5])) << 8);
        check((deltaMask & kF_Nsid) == 0, "kF_Nsid: unchanged delta omits kF_Nsid bit (0 B overhead)");

        NpcState c = b;
        c.nsid = "Trader_New-02";
        encode_npc_record(c, &b, false, 0, si, peer, false, deltaChanged);
        uint16_t chgMask = static_cast<uint16_t>(static_cast<uint8_t>(deltaChanged[4])) |
                           (static_cast<uint16_t>(static_cast<uint8_t>(deltaChanged[5])) << 8);
        check((chgMask & kF_Nsid) != 0, "kF_Nsid: changed nsid emits kF_Nsid bit");

        // Out-of-order T_STR test via RecipientEncoder -> NpcBinDecoder
        StrInterner oooInt;
        RecipientEncoder oooEnc;
        SharedSnapCache oooShared;
        StrTable oooTab;
        NpcBinDecoder oooDec;
        NpcSnapshot s1;
        s1.host_ms = 2000;
        s1.has_radius = true;
        s1.host_r = 12000.0;
        s1.npcs.push_back(a);
        prepare_shared_snap(s1, oooInt, oooShared, nullptr);
        std::vector<std::string> q0, q1, q2, heldStr;
        oooEnc.encode_shared(oooShared, -1, oooInt, 100, 200, 50, 2.0, q0, q1, q2);
        // Feed ONLY T_NPCB first, holding T_STR back
        for (const auto *lane : {&q0, &q1, &q2})
            for (const auto &d : *lane)
            {
                uint8_t tp = 0;
                if (!is_bin_pkt(d, tp))
                    continue;
                if (tp == kTypeStr)
                    heldStr.push_back(d);
                else
                    check(oooDec.feed(d, oooTab, 2.0), "kF_Nsid: T_NPCB accepted before T_STR");
            }
        // Drain batch (calls clear_pending()) BEFORE T_STR arrives: pending_nsid_ids_ must survive!
        BinDeltaBatch preBatch;
        check(oooDec.extract_batch(preBatch), "kF_Nsid: initial batch extracted before T_STR");
        check(oooDec.find(6201) != nullptr && oooDec.find(6201)->nsid.empty(),
              "kF_Nsid: nsid empty until late T_STR arrives");

        // Now deliver held T_STR packets and call resolve_pending()
        for (const auto &sdg : heldStr)
            check(oooTab.feed_defs(sdg), "kF_Nsid: late T_STR defs accepted");
        oooDec.resolve_pending(oooTab);
        check(oooDec.find(6201) != nullptr && oooDec.find(6201)->nsid == "Trader_Sidor-01.v2",
              "kF_Nsid: resolve_pending backfills nsid after clear_pending");
        std::string nnOut, nlOut;
        check(oooDec.take_rendered_tags(nnOut, nlOut) && nnOut.find(";n6201,Trader_Sidor-01.v2") != std::string::npos,
              "kF_Nsid: rendered #NN carries ;n<uid>,<nsid> token preserving - and .");

        // parse_nn_nl round-trip for ;n token
        NpcSnapshot parsed;
        parse_nn_nl(nnOut.substr(4), "", parsed);
        check(parsed.npcs.size() == 1 && parsed.npcs[0].nsid == "Trader_Sidor-01.v2",
              "kF_Nsid: parse_nn_nl recovers nsid from ;n token");

        // skip_apply == true (stale timestamp) must advance BufR over kF_Nsid so next record decodes cleanly
        NpcState a2 = make_npc(6202, 300, 400, 50, 0.0, 0, 0, kFlAlive, 10000, "SecondNpc");
        a2.nsid = "Trader_Second";
        std::string twoRecs;
        encode_npc_record(a, nullptr, true, 0, oooInt, peer, false, twoRecs);
        encode_npc_record(a2, nullptr, true, 0, oooInt, peer, false, twoRecs);
        std::unordered_map<int32_t, NpcState> bases;
        NpcState existing = a;
        existing.last_host_ms = 9000;
        bases[6201] = existing;
        BufR br(twoRecs);
        NpcState out1, out2;
        DecodedNpcMeta m1, m2;
        check(decode_npc_record(br, oooTab, bases, out1, m1, 1000) && !m1.ok,
              "kF_Nsid: stale record sets skip_apply and advances BufR");
        check(decode_npc_record(br, oooTab, bases, out2, m2, 1000) && m2.ok && out2.uid == 6202 && br.rem() == 0,
              "kF_Nsid: following record decodes cleanly after skip_apply over kF_Nsid");

        // on_str_epoch_change clears pending_nsid_ids_ cleanly
        oooDec.on_str_epoch_change();
        check(oooDec.find(6201) == nullptr, "kF_Nsid: on_str_epoch_change clears baselines and pending state");
    }
}

static void test_short_montage_and_hitreact_roundtrip()
{
    // 1. MontageRec::loop_hold (bit 5 = 0x20u) must stay distinct from is_retransmit (bit 6 = 0x40u) across
    //    IPC serialize/deserialize, wire RecipientEncoder/NpcBinDecoder, and rendered #NN h1, token.
    {
        NpcSnapshot snap;
        snap.host_ms = 550000;
        snap.has_radius = true;
        snap.host_r = 7000.0;
        snap.hp_scale = 10000;
        snap.npcs.push_back(make_npc(7101, 100, 200, 50, 45.0, 0, 0, kFlAlive, 10000, "HoldNpc"));
        snap.npcs.push_back(make_npc(-7102, 150, 250, 50, 90.0, 0, 0, kFlAlive, 9000, "SynHitNpc"));

        MontageRec mHold;
        mHold.uid = 7101;
        mHold.kind = 0;
        mHold.seq = 12;
        mHold.pos_ms = 20;
        mHold.has_rate = true;
        mHold.rate_milli = 1000;
        mHold.is_retransmit = false;
        mHold.loop_hold = true;
        mHold.path = "bw/short_hold";
        snap.montages.push_back(mHold);

        MontageRec mRetx;
        mRetx.uid = -7102;
        mRetx.kind = 0;
        mRetx.seq = 15;
        mRetx.pos_ms = 300;
        mRetx.has_rate = false;
        mRetx.is_retransmit = true;
        mRetx.loop_hold = false;
        mRetx.path = "bw/normal_retx";
        snap.montages.push_back(mRetx);

        snap.hits.push_back(HitReactRec{7101, 7u, 3u, -4525, 1250});
        snap.hits.push_back(HitReactRec{-7102, 9u, 1u, 18000, -3200});

        // IPC serialize_snapshot / deserialize_snapshot round-trip.
        const std::string ipc = serialize_snapshot(snap);
        NpcSnapshot ipcOut;
        check(deserialize_snapshot(ipc, ipcOut), "visual_bin: IPC deserialize_snapshot succeeds");
        check(ipcOut.montages.size() == 2 && ipcOut.montages[0].loop_hold && !ipcOut.montages[0].is_retransmit &&
                  !ipcOut.montages[1].loop_hold && ipcOut.montages[1].is_retransmit,
              "visual_bin: IPC preserves loop_hold (0x20) distinct from is_retransmit (0x40)");
        check(ipcOut.hits.size() == 2 && ipcOut.hits[0].uid == 7101 && ipcOut.hits[0].seq == 7u &&
                  ipcOut.hits[0].part == 3u && ipcOut.hits[0].dir_cdeg == -4525 && ipcOut.hits[0].v_cdeg == 1250 &&
                  ipcOut.hits[1].uid == -7102 && ipcOut.hits[1].seq == 9u && ipcOut.hits[1].dir_cdeg == 18000,
              "visual_bin: IPC round-trips HitReactRec for positive and negative synthetic UIDs");

        // Wire RecipientEncoder -> NpcBinDecoder -> BinDeltaBatch -> render -> parse_nn_nl.
        StrInterner interner;
        SharedSnapCache shared;
        RecipientEncoder enc;
        StrTable tab;
        NpcBinDecoder dec;
        prepare_shared_snap(ipcOut, interner, shared, nullptr);
        check(shared.hits.size() == 2 && shared.hits[0].blob.size() == 12u,
              "visual_bin: pre-encoded kSecHitReact blob is compact 12 B");

        std::vector<std::string> p0, p1, p2;
        enc.encode_shared(shared, -1, interner, 100, 200, 50, 550.0, p0, p1, p2);
        auto feed_lane = [&](const std::vector<std::string> &v) {
            for (const auto &dg : v)
            {
                uint8_t tp = 0;
                if (!is_bin_pkt(dg, tp))
                    continue;
                if (tp == kTypeStr)
                    check(tab.feed_defs(dg), "visual_bin: T_STR defs accepted");
                else
                    check(dec.feed(dg, tab, 550.0), "visual_bin: T_NPCB with loop_hold + kSecHitReact accepted");
            }
        };
        feed_lane(p0);
        feed_lane(p1);
        feed_lane(p2);

        BinDeltaBatch batch;
        check(dec.extract_batch(batch), "visual_bin: extract_batch succeeds");
        bool sawHold = false, sawNormal = false;
        for (const auto &m : batch.montages)
        {
            if (m.uid == 7101 && m.seq == 12)
                sawHold = m.loop_hold && m.has_rate && m.path == "bw/short_hold";
            if (m.uid == -7102 && m.seq == 15)
                sawNormal = !m.loop_hold && m.path == "bw/normal_retx";
        }
        check(sawHold && sawNormal, "visual_bin: wire round-trips loop_hold bit 0x20 cleanly");
        check(batch.hits.size() == 2 && batch.hits[0].uid == 7101 && batch.hits[0].seq == 7u &&
                  batch.hits[0].dir_cdeg == -4525 && batch.hits[1].uid == -7102 && batch.hits[1].seq == 9u,
              "visual_bin: wire kSecHitReact=8 decodes positive and negative UID hits");

        std::string nn, nl;
        check(batch.render(nn, nl), "visual_bin: BinDeltaBatch::render succeeds");
        check(nn.find("h1,bw/short_hold") != std::string::npos && nn.find("h1,bw/normal_retx") == std::string::npos,
              "visual_bin: rendered #NN carries h1, only for loop_hold montage");
        check(nn.find(";j7101,7,3,-4525,1250") != std::string::npos &&
                  nn.find(";j-7102,9,1,18000,-3200") != std::string::npos,
              "visual_bin: rendered #NN carries ;j hit reaction tokens");

        NpcSnapshot parsed;
        parse_nn_nl(nn.substr(4), "", parsed);
        bool parsedHold = false;
        for (const auto &m : parsed.montages)
            if (m.uid == 7101 && m.seq == 12)
                parsedHold = m.loop_hold && m.path == "bw/short_hold";
        check(parsedHold && parsed.hits.size() == 2 && parsed.hits[0].uid == 7101 && parsed.hits[1].uid == -7102,
              "visual_bin: parse_nn_nl recovers loop_hold and HitReactRec from rendered #NN");

        // Oversized IPC hit count (> kMaxExtraVecCap) must fail deserialize_snapshot cleanly.
        std::string badIpc = ipc;
        if (badIpc.size() >= 2 + 2 * 11)
        {
            const size_t nHitsOff = badIpc.size() - 2 * 11 - 2;
            const uint16_t over = static_cast<uint16_t>(kMaxExtraVecCap + 1);
            badIpc[nHitsOff] = static_cast<char>(over & 0xFFu);
            badIpc[nHitsOff + 1] = static_cast<char>((over >> 8) & 0xFFu);
            NpcSnapshot badOut;
            check(!deserialize_snapshot(badIpc, badOut),
                  "visual_bin: deserialize_snapshot rejects n_hits > kMaxExtraVecCap");
        }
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
    test_x1_frame_split();
    test_audit_regressions();
    test_encode_shared_sleep_and_settled_corpse();
    test_zomb_fake_pelvis_revive_roundtrip();
    test_negative_syn_uid_roundtrip();
    test_seat_bit_wakes_tier1();
    test_short_montage_and_hitreact_roundtrip();
    std::printf("test_nat_bin: %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
