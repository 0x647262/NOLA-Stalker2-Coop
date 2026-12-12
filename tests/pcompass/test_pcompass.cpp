#include "s2m_pcompass_logic.h"

#include <cmath>
#include <cstdio>
#include <limits>

static int fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
}

static int count(const std::vector<pcomp::Op> &ops, bool add, int view)
{
    int n = 0;
    for (const auto &o : ops)
        if (o.add == add && o.view == view)
            ++n;
    return n;
}

static bool fresh_of(const std::vector<pcomp::Op> &ops, int view)
{
    for (const auto &o : ops)
        if (o.add && o.view == view)
            return o.fresh;
    return false;
}

int main()
{
    using namespace pcomp;
    check(kPartyLeader == 29, "EMarkerType::PartyLeader is 29");

    for (int v = 0; v < kViews; ++v)
    {
        uint32_t u = static_cast<uint32_t>(uid_for(v));
        check(u >= kUidNoObject && u < kUidReserved, "synthetic uid: no object-table link, below the reserved range");
        check(synthetic(uid_for(v)) && view_of(uid_for(v)) == v,
              "synthetic uid recognised and mapped back to its view");
    }
    check(uid_for(1) == uid_for(0) + 1 && uid_for(3) != uid_for(2), "one uid per view");
    check(!synthetic(0) && !synthetic(3216) && !synthetic(uid_for(kViews)) && view_of(77) == -1,
          "stock uids are never ours");

    check(cell(0, 0) == 0 && cell(-5000, -99999) == 0, "cell: origin and negatives land in cell 0");
    check(cell(10150 * 3 + 1, 0) == 3, "cell: x axis steps every 101.5 m");
    check(cell(0, 10150 * 2 + 1) == 2 * kGridSide, "cell: y axis steps rows of 0x50");
    check(cell(1e9, 1e9) == (kGridSide - 1) + (kGridSide - 1) * kGridSide,
          "cell: far positions clamp to the last row and column");
    check(cell(10150.0 * 0x4e + 1, 0) == 0x4e && cell(10150.0 * 0x4f + 1, 0) == 0x4f,
          "cell: clamp starts above 0x4e like the game");
    check(cell_valid(0) && cell_valid(kGridCells - 1) && !cell_valid(kGridCells) && !cell_valid(kNoCell),
          "cell_valid bounds");

    check(fade_byte_known(0x08) && fade_byte_known(0x28) && fade_byte_known(0x48) && !fade_byte_known(0x00) &&
              !fade_byte_known(0x18),
          "fade mask byte: stock or patched only");
    check(fade_byte(true) == 0x28 && fade_byte(false) == 0x08, "fade mask: bit 29 (PartyLeader) added when on");
    check(fade_byte(true, kHubLeader) == 0x48 && fade_byte(false, kHubLeader) == 0x08,
          "fade mask: bit 30 (HubLeader) added when on");
    check(marker_type(29) == 29 && marker_type(30) == 30 && marker_type(0) == 29 && marker_type(99) == 29,
          "marker_type clamps out-of-range values to PartyLeader");
    check((0x28001c00u >> kPartyLeader & 1u) == 1u && (0x08001c00u >> kPartyLeader & 1u) == 0u,
          "patched mask includes type 29, stock does not");
    check((0x28001c00u & 0x08001c00u) == 0x08001c00u, "patched mask keeps the stock quest types");

    Flags none{};
    Flags present{};
    Flags want{};
    check(plan(present, want, true).empty(), "no partner, no record: no calls");

    want[0] = true;
    auto ops = plan(present, want, true);
    check(ops.size() == 1 && count(ops, true, 0) == 1 && fresh_of(ops, 0), "partner joins: one fresh add");

    present[0] = true;
    ops = plan(present, want, true);
    check(ops.size() == 1 && count(ops, true, 0) == 1 && !fresh_of(ops, 0),
          "steady: the record is re-placed, not re-created");

    want[1] = want[2] = want[3] = true;
    ops = plan(present, want, true);
    check(ops.size() == 4 && count(ops, true, 1) == 1 && fresh_of(ops, 1) && !fresh_of(ops, 0),
          "four partners: one add each, only the new ones fresh");

    present = Flags{true, true, true, true};
    want[1] = false;
    ops = plan(present, want, true);
    check(count(ops, false, 1) == 1 && count(ops, true, 1) == 0 && ops.size() == 4,
          "partner 2 leaves: its record removed, the others kept");

    present = Flags{true, false, true, true};
    ops = plan(present, want, false);
    check(ops.size() == 3 && count(ops, false, 0) == 1 && count(ops, false, 2) == 1 && count(ops, false, 3) == 1,
          "pcompass=0: every present record removed, none added");
    check(plan(none, want, false).empty(), "pcompass=0 steady: no calls");

    present = Flags{false, true, false, false};
    want = Flags{false, false, false, false};
    ops = plan(present, want, true);
    check(ops.size() == 1 && count(ops, false, 1) == 1, "ghost record after a world load (partner gone): removed");

    present = Flags{true, false, false, false};
    want = Flags{true, false, false, false};
    ops = plan(present, want, true);
    check(ops.size() == 1 && !fresh_of(ops, 0),
          "record restored by the game after a load for a live partner: adopted, not duplicated");

    check(start_state(1, true) == 3 && start_state(2, true) == 3,
          "new marker starts Explored (EMarkerState 3), visible at any distance");
    check(start_state(3, true) == 3, "Explored stays Explored");
    check(start_state(1, false) == 1 && start_state(2, false) == 2, "pcompexpl=0: stock discovery state kept");

    // Dedicated PDA World Map peer marker slot (pmapmark / kMapUidBase)
    check(kMapUidBase == 0x0BB20000u, "kMapUidBase is 0x0BB20000");
    for (int v = 0; v < kViews; ++v)
    {
        uint32_t u = static_cast<uint32_t>(map_uid_for(v));
        check(u >= kUidNoObject && u < kUidReserved, "map synthetic uid in safe no-object range");
        check(is_map_synthetic(u) && map_view_of(map_uid_for(v)) == v, "map synthetic uid recognised and mapped");
        check(!synthetic(map_uid_for(v)) && !is_dead_synthetic(map_uid_for(v)),
              "map synthetic uid disjoint from party and dead ranges");
        check(!is_map_synthetic(static_cast<uint32_t>(uid_for(v))) &&
                  !is_map_synthetic(static_cast<uint32_t>(dead_uid_for(v))),
              "party and dead uids not recognised as map synthetic");
    }
    check(map_uid_for(1) == map_uid_for(0) + 1 && map_uid_for(3) != map_uid_for(2), "one map uid per view");
    check(!is_map_synthetic(0) && !is_map_synthetic(3216) &&
              !is_map_synthetic(static_cast<uint32_t>(map_uid_for(kViews))) && map_view_of(77) == -1 &&
              map_view_of(map_uid_for(kViews)) == -1,
          "stock and out-of-range uids are never map synthetic");
    check(map_marker_type(0) == 0 && map_marker_type(-5) == 0 && map_marker_type(36) == 0 && map_marker_type(99) == 0,
          "pmapmark=0 or out-of-range disables map slot");
    check(map_marker_type(1) == 1 && map_marker_type(29) == 29 && map_marker_type(30) == 30 &&
              map_marker_type(35) == 35,
          "pmapmark 1..35 selects EMarkerType");
    present = Flags{true, false, false, false};
    want = Flags{true, false, false, false};
    ops = plan(present, want, map_marker_type(0) > 0);
    check(ops.size() == 1 && count(ops, false, 0) == 1, "pmapmark=0 removes present map marker");
    ops = plan(Flags{}, want, map_marker_type(30) > 0);
    check(ops.size() == 1 && count(ops, true, 0) == 1 && fresh_of(ops, 0),
          "pmapmark=30 adds fresh map marker for live peer");

    // Synced PDA Custom Waypoints (kWpUidBase / PlayerLandmark)
    check(kWpUidBase == 0x0BB30000u, "kWpUidBase is 0x0BB30000");
    check(kFollowLandmark == 5 && kPlayerLandmarkDanger == 6 && kPlayerLandmarkRadiation == 7 &&
              kPlayerLandmarkLoot == 8 && kPlayerLandmarkAnomaly == 9,
          "EMarkerType player landmark enum values 5..9");
    check(!is_player_landmark(0) && !is_player_landmark(4) && is_player_landmark(5) && is_player_landmark(6) &&
              is_player_landmark(7) && is_player_landmark(8) && is_player_landmark(9) && !is_player_landmark(10) &&
              !is_player_landmark(kDeadBody) && !is_player_landmark(kPartyLeader) && !is_player_landmark(kHubLeader),
          "is_player_landmark accepts 5..9 only");
    for (int v = 0; v < kViews; ++v)
    {
        uint32_t wu = static_cast<uint32_t>(wp_uid_for(v));
        uint32_t pu = static_cast<uint32_t>(uid_for(v));
        uint32_t du = static_cast<uint32_t>(dead_uid_for(v));
        uint32_t mu = static_cast<uint32_t>(map_uid_for(v));
        check(wu >= kUidNoObject && wu < kUidReserved, "wp synthetic uid in safe no-object range");
        check(is_wp_synthetic(wu) && wp_view_of(wp_uid_for(v)) == v, "wp synthetic uid recognised and mapped");
        check(!synthetic(wp_uid_for(v)) && !is_dead_synthetic(wp_uid_for(v)) && !is_map_synthetic(wu),
              "wp synthetic uid disjoint from party, dead, and map ranges");
        check(!is_wp_synthetic(pu) && !is_wp_synthetic(du) && !is_wp_synthetic(mu),
              "party, dead, and map uids not recognised as wp synthetic");
        check(is_any_synthetic(pu) && is_any_synthetic(du) && is_any_synthetic(mu) && is_any_synthetic(wu),
              "is_any_synthetic matches all 4 synthetic UID ranges");
    }
    check(wp_uid_for(1) == wp_uid_for(0) + 2 && wp_uid_for(3) != wp_uid_for(2),
          "wp parity uids are 2-strided per slot");
    check(!is_wp_synthetic(0) && !is_wp_synthetic(3216) &&
              !is_wp_synthetic(static_cast<uint32_t>(wp_slot_uid(kWpMaxSlots, 0))) && wp_slot_of(77) == -1 &&
              wp_slot_of(wp_slot_uid(kWpMaxSlots, 0)) == -1 && !is_any_synthetic(0) && !is_any_synthetic(3216),
          "stock and out-of-range uids (>= 128 wp uids) are never wp or any synthetic");

    // Multi-pin 128-UID span (64 slots x 2 parities: 0x0BB30000..0x0BB3007F)
    for (int s = 0; s < kWpMaxSlots; ++s)
    {
        for (int p = 0; p < kMarkParities; ++p)
        {
            const int32_t u = wp_slot_uid(s, p);
            const uint32_t uu = static_cast<uint32_t>(u);
            check(uu >= 0x0BB30000u && uu <= 0x0BB3007Fu, "wp slot uid inside 128-UID span");
            check(is_wp_synthetic(uu) && is_any_synthetic(uu), "wp slot uid recognized as wp + any synthetic");
            check(wp_slot_of(u) == s && wp_parity_of(u) == p, "wp slot uid maps back to slot and parity");
        }
    }
    check(!is_wp_synthetic(0x0BB30080u) && !is_any_synthetic(0x0BB30080u), "0x0BB30080 is outside 128-UID span");

    // Multi-pin #WP wire format (1-pin backward-compatible + 16-pin list)
    {
        std::vector<WpPin> parsedList;
        check(parse_wp_list("5,402400,-578998,126", parsedList) && parsedList.size() == 1 && parsedList[0].uid == 0 &&
                  parsedList[0].mark == 5 && parsedList[0].x == 402400.0,
              "parse_wp_list backward-compatible with legacy 1-pin wire format");

        std::vector<WpPin> twenty;
        for (int i = 20; i >= 1; --i)
            twenty.push_back({1000 + i, static_cast<uint8_t>(5 + (i % 5)), 1000.0 * i, -2000.0 * i, 100.0});
        const std::string wire = format_wp_list(twenty);
        check(!wire.empty() && wire.size() < 640, "format_wp_list caps 16 pins cleanly within single-frame budget");
        check(parse_wp_list(wire, parsedList) && parsedList.size() == static_cast<size_t>(kWpMaxPerPeer) &&
                  parsedList[0].uid == 1001 && parsedList[15].uid == 1016,
              "format_wp_list sorts deterministically by uid and round-trips 16 pins");
        check(!parse_wp_list("1001,5,100,200,300;bad", parsedList) && parsedList.empty(),
              "parse_wp_list rejects malformed multi-pin entries");
    }

    // Multi-pin slot planner: fair 16/peer quota (64 total), zero same-UID Del+Add on icon type change,
    // and 3-4P disconnect pid stability across view reindexing
    {
        WpSlotTable slots{};
        WpSlotFlags live{};

        // 4 peers each asking for 18 pins -> fair 16/peer = 64 total, zero starvation
        std::vector<WpPeerWant> fourPeers;
        for (int pid = 1; pid <= 4; ++pid)
        {
            WpPeerWant pw;
            pw.pid = pid;
            for (int k = 1; k <= 18; ++k)
                pw.pins.push_back({pid * 100 + k, 5, 500.0 * k, 500.0 * pid, 100.0});
            fourPeers.push_back(std::move(pw));
        }
        auto ops4 = plan_wp_slots(slots, live, fourPeers, true);
        int perPid[5]{};
        for (const auto &op : ops4)
        {
            check(op.action == WpSlotAction::Create && op.newUid != 0, "fresh multi-pin op is Create");
            if (op.pid >= 1 && op.pid <= 4)
                ++perPid[op.pid];
            live[static_cast<size_t>(op.slot)] = true;
        }
        check(ops4.size() == 64 && perPid[1] == 16 && perPid[2] == 16 && perPid[3] == 16 && perPid[4] == 16,
              "4 peers x 18 requested pins allocate fair 16/peer (64 total)");

        // Icon type change on pid=3 pin 301 -> Recreate with newUid != oldUid (NEVER same-UID Del+Add!)
        fourPeers[2].pins[0].mark = kPlayerLandmarkDanger;
        auto opsType = plan_wp_slots(slots, live, fourPeers, true);
        check(opsType.size() == 1 && opsType[0].action == WpSlotAction::Recreate && opsType[0].pid == 3 &&
                  opsType[0].remote_uid == 301 && opsType[0].oldUid != opsType[0].newUid &&
                  is_wp_synthetic(static_cast<uint32_t>(opsType[0].newUid)),
              "icon type change rotates parity UID (zero same-frame Del+Add on same UID)");

        // Pure move (> 100 cm) within same cell & same mark -> MoveInPlace (no Del+Add!)
        fourPeers[2].pins[1].x += 150.0;
        auto opsMove = plan_wp_slots(slots, live, fourPeers, true);
        check(opsMove.size() == 1 && opsMove[0].action == WpSlotAction::MoveInPlace && opsMove[0].pid == 3 &&
                  opsMove[0].remote_uid == 302,
              "in-cell move (> 100 cm) updates in place without Del+Add");

        // 3-4P disconnect: pid=2 leaves; remaining peers [pid=1, pid=3, pid=4] shift view indices ->
        // ONLY pid=2's 16 slots are removed; pid=3 and pid=4 keep their exact slots untouched!
        std::vector<WpPeerWant> afterLeave = {fourPeers[0], fourPeers[2], fourPeers[3]};
        auto opsLeave = plan_wp_slots(slots, live, afterLeave, true);
        int remPid2 = 0;
        bool touchedOther = false;
        for (const auto &op : opsLeave)
        {
            if (op.action == WpSlotAction::Remove && op.pid == 2)
                ++remPid2;
            else
                touchedOther = true;
            live[static_cast<size_t>(op.slot)] = false;
        }
        check(remPid2 == 16 && !touchedOther,
              "3-4P disconnect removes only departed pid's 16 pins; remaining pids stay stable across view shift");

        // Save/disable strip: pwpsync=0 removes all 48 remaining active slots cleanly
        auto opsStrip = plan_wp_slots(slots, live, afterLeave, false);
        check(opsStrip.size() == 48, "pwpsync=0 / save-hold strips all remaining active multi-pin slots");
    }

    // format_wp / parse_wp round-trip & malformed rejection
    check(format_wp(false, 100.0, 200.0, 300.0, kFollowLandmark).empty(), "format_wp cleared produces empty string");
    check(format_wp(true, 402400.4, -578997.6, 125.5, kFollowLandmark) == "5,402400,-578998,126",
          "format_wp rounds coords to integer cm");
    check(format_wp(true, 0.0, -0.0, 0.0, kPlayerLandmarkLoot) == "8,0,0,0", "format_wp normalizes -0.0 to 0");
    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    check(format_wp(true, qnan, 0, 0, 5).empty() && format_wp(true, 0, inf, 0, 5).empty() &&
              format_wp(true, 0, 0, -inf, 5).empty(),
          "format_wp rejects NaN and Inf");
    check(format_wp(true, 100, 200, 300, kPartyLeader).empty() && format_wp(true, 100, 200, 300, 0).empty() &&
              format_wp(true, kWpMaxCoordCm + 1.0, 0, 0, 5).empty(),
          "format_wp rejects non-landmark mark or out-of-range coord");

    WpState parsed{};
    for (uint8_t m = kPlayerLandmarkMin; m <= kPlayerLandmarkMax; ++m)
    {
        std::string wire = format_wp(true, 402400.0 + m * 10.0, -578997.0, 350.0, m);
        check(!wire.empty() && parse_wp(wire, parsed) && parsed.on && parsed.mark == m &&
                  parsed.x == 402400.0 + m * 10.0 && parsed.y == -578997.0 && parsed.z == 350.0,
              "format_wp/parse_wp round-trip for all player landmark types 5..9");
    }
    check(parse_wp("", parsed) && !parsed.on, "parse_wp empty string clears waypoint");
    parsed.on = true;
    check(parse_wp("0", parsed) && !parsed.on, "parse_wp \"0\" clears waypoint");
    check(parse_wp("6,1234.5,-5678.25,90.0", parsed) && parsed.on && parsed.mark == 6 &&
              std::fabs(parsed.x - 1234.5) < 1e-6 && std::fabs(parsed.y - (-5678.25)) < 1e-6 &&
              std::fabs(parsed.z - 90.0) < 1e-6,
          "parse_wp accepts decimal coordinates");

    const char *badWps[] = {
        "5,nan,0,0",      "5,0,NaN,0",         "5,0,0,inf",      "5,-inf,0,0",      "5,1e5,0,0",
        "5,100,200",      "5,100,200,300,400", "5,100,200,300,", ",100,200,300",    "5,,200,300",
        "4,100,200,300",  "10,100,200,300",    "29,100,200,300", "256,100,200,300", "5,100.,200,300",
        "5, 100,200,300", "5,100,200,300abc",  "5,99999999,0,0", "garbage",         "5,-",
    };
    for (const char *bad : badWps)
    {
        parsed = {true, 5, 1, 2, 3};
        check(!parse_wp(bad, parsed) && !parsed.on, "parse_wp rejects malformed/NaN/Inf/out-of-range wire string");
    }

    // plan_wp create / steady / move / clear / flag-off / multi-view
    WpStates wpPres{};
    WpStates wpWant{};
    check(plan_wp(wpPres, wpWant, true).empty(), "plan_wp: no peer wp, no present: empty");

    wpWant[0] = {true, kFollowLandmark, 402400.0, 578997.0, 120.0};
    auto wops = plan_wp(wpPres, wpWant, true);
    check(wops.size() == 1 && wops[0].action == WpAction::Create && wops[0].view == 0 &&
              wops[0].mark == kFollowLandmark && wops[0].x == 402400.0,
          "plan_wp: peer places waypoint -> Create");

    wpPres[0] = wpWant[0];
    check(plan_wp(wpPres, wpWant, true).empty(), "plan_wp: steady waypoint -> no ops");

    wpWant[0].x += 50.0;
    check(plan_wp(wpPres, wpWant, true).empty(), "plan_wp: small move (50 cm <= 100 cm) -> no ops");
    wpWant[0].x = wpPres[0].x + kWpMoveCm;
    check(plan_wp(wpPres, wpWant, true).empty(), "plan_wp: exact threshold move (100 cm) -> no ops");

    wpWant[0].x = wpPres[0].x + 101.0;
    wops = plan_wp(wpPres, wpWant, true);
    check(wops.size() == 1 && wops[0].action == WpAction::Move && wops[0].view == 0 && wops[0].x == wpPres[0].x + 101.0,
          "plan_wp: move > 100 cm -> Move");

    wpWant[0] = wpPres[0];
    wpWant[0].mark = kPlayerLandmarkDanger;
    wops = plan_wp(wpPres, wpWant, true);
    check(wops.size() == 1 && wops[0].action == WpAction::Move && wops[0].view == 0 &&
              wops[0].mark == kPlayerLandmarkDanger,
          "plan_wp: mark type change at same coords -> Move");

    wpWant[0] = {};
    wops = plan_wp(wpPres, wpWant, true);
    check(wops.size() == 1 && wops[0].action == WpAction::Remove && wops[0].view == 0,
          "plan_wp: peer clears waypoint -> Remove");

    // Multi-view simultaneous create, move, steady, remove
    wpPres = {};
    wpWant = {};
    wpPres[0] = {true, 5, 1000.0, 2000.0, 100.0}; // steady
    wpWant[0] = {true, 5, 1020.0, 2000.0, 100.0};
    wpPres[1] = {true, 6, 3000.0, 4000.0, 100.0}; // moved
    wpWant[1] = {true, 6, 3500.0, 4000.0, 100.0};
    wpPres[2] = {true, 7, 5000.0, 6000.0, 100.0}; // removed
    wpWant[3] = {true, 8, 7000.0, 8000.0, 200.0}; // created
    wops = plan_wp(wpPres, wpWant, true);
    check(wops.size() == 3 && wops[0].action == WpAction::Move && wops[0].view == 1 &&
              wops[1].action == WpAction::Remove && wops[1].view == 2 && wops[2].action == WpAction::Create &&
              wops[2].view == 3,
          "plan_wp: multi-view steady/move/remove/create");

    wops = plan_wp(wpPres, wpWant, false);
    check(wops.size() == 3 && wops[0].action == WpAction::Remove && wops[0].view == 0 &&
              wops[1].action == WpAction::Remove && wops[1].view == 1 && wops[2].action == WpAction::Remove &&
              wops[2].view == 2,
          "plan_wp: pwpsync=0 removes all present waypoints and creates none");
    check(plan_wp(WpStates{}, wpWant, false).empty(), "plan_wp: pwpsync=0 steady -> no ops");

    WpStates ghostPres{};
    ghostPres[2] = {true, 5, 100.0, 200.0, 300.0};
    wops = plan_wp(ghostPres, WpStates{}, true);
    check(wops.size() == 1 && wops[0].action == WpAction::Remove && wops[0].view == 2,
          "plan_wp: ghost waypoint after load removed");

    // 9D-#5: synthetic UID ranges vs non-synthetic HubLeader (30) markers
    check(kHubLeader == 30 && marker_type(30) == 30, "kHubLeader is 30 and marker_type(30) keeps 30");
    check(!is_any_synthetic(0x1234u) && !is_any_synthetic(0x0BA00000u) && !is_any_synthetic(0x0BB00008u) &&
              !is_any_synthetic(0x0BB40000u),
          "non-synthetic and out-of-range 0x0BB UIDs are not is_any_synthetic");
    check((0x0BB00004u & 0xFFF00000u) == 0x0BB00000u && (0x1234u & 0xFFF00000u) != 0x0BB00000u,
          "0x0BB prefix isolates orphaned synthetic UIDs without touching stock HubLeader UIDs");

    // 2-parity party-marker UIDs: both 0xbb00000 and 0xbb00001 belong to view 0 and must resolve
    // through the same synthetic classifier used by the orphan purge and tooltip scan.
    for (int v = 0; v < kViews; ++v)
    {
        for (int p = 0; p < kMarkParities; ++p)
        {
            int32_t u = mark_uid(static_cast<int32_t>(kUidBase), v, p);
            check(mark_synthetic(u, static_cast<int32_t>(kUidBase), kViews), "parity uid is synthetic");
            check(mark_view_of(u, static_cast<int32_t>(kUidBase), kViews) == v, "parity uid maps to its view");
            check(mark_parity_of(u, static_cast<int32_t>(kUidBase), kViews) == p, "parity uid keeps its parity");
            check(is_any_synthetic(static_cast<uint32_t>(u)), "is_any_synthetic sees both parities");
        }
    }
    check(mark_view_of(0x0BB00001, static_cast<int32_t>(kUidBase), kViews) == 0 &&
              mark_view_of(0x0BB00000, static_cast<int32_t>(kUidBase), kViews) == 0 && is_any_synthetic(0x0BB00001u),
          "0xbb00000 and 0xbb00001 resolve to view 0");

    // Rebucket deferral while the World Map page is open, flushed on the first closed tick.
    RebucketGate rg = rebucket_gate(true, true, false, true);
    check(rg.pend && !rg.run, "rebucket: an open map parks the recreate");
    rg = rebucket_gate(true, false, false, true);
    check(!rg.pend && !rg.run, "rebucket: open map without a needed recreate stays idle");
    rg = rebucket_gate(false, true, true, false);
    check(!rg.pend && rg.run, "rebucket: pending recreate flushes immediately when the map closes");
    rg = rebucket_gate(false, true, false, false);
    check(!rg.pend && !rg.run, "rebucket: closed map waits out the rebuild delay");
    rg = rebucket_gate(false, true, false, true);
    check(!rg.pend && rg.run, "rebucket: closed map runs once the rebuild delay elapsed");

    if (fails == 0)
        std::printf("ok test_pcompass\n");
    return fails ? 1 : 0;
}
