// Offline checks for the pure shooting-audio decision logic: frame-rate flush
// gating, the bounded per-epoch preload queue and the per-frame idle gate.
#include "../../src/s2m_audio_logic.h"
#include "../../src/s2m_wshot_logic.h"
#include "../../src/s2m_wvoice_logic.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace s2m_wshot::wlogic;

namespace
{
int g_fail = 0, g_ok = 0;
void check(bool c, const char *what)
{
    if (c)
        ++g_ok;
    else
    {
        ++g_fail;
        std::printf("FAIL %s\n", what);
    }
}

// Mirrors the frame-tick caller: only a positive plan stamps the gate and
// picks the lane.
struct Flusher
{
    double flushAt = 0;
    int emitted = 0, urgentP0 = 0, urgent = 0;
};

bool tick(Flusher &f, double now, bool pend, bool ply)
{
    const FlushPlan p = flush_plan(now, f.flushAt, pend, ply);
    if (!p.emit)
        return false;
    f.flushAt = now;
    ++f.emitted;
    if (p.ply)
        ++f.urgentP0;
    else
        ++f.urgent;
    return true;
}

void test_flush()
{
    Flusher f;
    check(!tick(f, 1.0, false, false), "empty tick does not emit");
    check(f.flushAt == 0.0, "empty tick does not stamp the flush gate");
    check(!tick(f, 1.029, false, false) && f.flushAt == 0.0, "repeated empty ticks never stamp the gate");

    check(tick(f, 1.01, true, false), "a non-player line emits once the gate is open");
    check(f.urgent == 1 && f.urgentP0 == 0, "a non-player line takes the shared urgent lane");
    check(!tick(f, 1.02, true, false), "a non-player line inside 30 ms waits");
    check(tick(f, 1.041, true, false), "a non-player line after 30 ms emits");
    check(f.emitted == 2, "batched non-player ticks coalesce");

    check(tick(f, 1.042, true, true), "a player shot bypasses the 30 ms gate");
    check(f.urgentP0 == 1 && f.urgent == 2, "a player shot takes the priority-zero lane");
    check(tick(f, 1.043, true, true), "consecutive player shots are never batched away");
    check(f.urgentP0 == 2, "each player flush requests the priority-zero lane");

    check(!flush_plan(5.0, 4.99, false, true).emit, "an empty set of lines never emits, even for a player key");
    check(flush_plan(4.0 + kFlushGap, 4.0, true, false).emit, "the cooldown boundary is inclusive");
    check(!flush_plan(4.0 + kFlushGap - 0.001, 4.0, true, false).emit, "just under the cooldown still waits");
}

void test_ply_names()
{
    check(is_ply_name("PLY"), "'PLY' is the host-side player key");
    check(is_ply_name("PLY3"), "'PLY3' is a per-view player key");
    check(is_ply_name("PLY1234"), "seven character player keys are accepted");
    check(!is_ply_name("PLY12345"), "eight character names are not player keys");
    check(!is_ply_name("PLX"), "a wrong prefix is not a player key");
    check(!is_ply_name("PLY1x"), "a non-digit suffix is not a player key");
    check(!is_ply_name("PL"), "a short name is not a player key");
    check(!is_ply_name("npc_stalker"), "an NPC name is not a player key");

    check(pend_key_ply("PLY,s,SK_AK74"), "player shot queue keys are detected");
    check(pend_key_ply("PLY2,s,SK_AK74"), "relayed player shot queue keys are detected");
    check(!pend_key_ply("npc_stalker_01,s,SK_AK74"), "NPC shot queue keys are not player keys");
    check(pend_key_ply("PLY"), "a bare player key is detected");
}

void test_preload_queue()
{
    PreloadQueue q;
    check(q.size() == 0 && !q.known("/Game/a"), "a fresh queue is empty");
    check(q.add("/Game/a", false), "the first path is accepted");
    check(!q.add("/Game/a", true), "a repeated path inside one epoch is deduplicated");
    check(q.size() == 1, "deduplication does not grow the queue");
    check(q.known("/Game/a"), "an accepted path is remembered");

    for (int i = 0; i < (int)kPreloadCap + 4; ++i)
        q.add("/Game/fill" + std::to_string(i), true);
    check(q.size() == kPreloadCap, "the queue stops at its cap");
    check(!q.known("/Game/fill" + std::to_string((int)kPreloadCap + 3)), "a dropped path keeps no dedupe mark");

    PreloadItem it;
    std::vector<std::string> order;
    while (q.pop(it))
        order.push_back(it.path);
    check(order.size() == kPreloadCap, "every queued path pops");
    check(!order.empty() && order.front() == "/Game/a", "the queue preserves insertion order");
    check(!q.pop(it), "popping an empty queue reports nothing");

    PreloadQueue ep;
    ep.add("/Game/a");
    check(!ep.epoch_begin(0), "the initial epoch is not a change");
    check(ep.epoch_begin(7), "a new world epoch is reported");
    check(ep.size() == 0 && !ep.known("/Game/a"), "a new epoch clears the queue and the dedupe set");
    check(ep.add("/Game/a"), "paths queue again inside the new epoch");
    check(!ep.epoch_begin(7), "the same epoch is reported once");

    ep.reset();
    check(ep.size() == 0 && ep.epoch == 0, "shutdown reset clears the queue and the epoch");
    check(ep.add("/Game/b"), "the queue accepts work again after a reset");

    PreloadQueue fq;
    fq.add("/Game/a");
    fq.forget("/Game/a");
    check(!fq.known("/Game/a") && fq.size() == 1, "forget clears only the dedupe mark");
    check(fq.add("/Game/a"), "a forgotten path can be retried");

    PreloadQueue sq;
    PreloadItem si;
    check(sq.add("/Game/sk", false, "AK74"), "a path queues with the weapon it was offered for");
    check(sq.pop(si) && si.sk == "AK74", "the queued item keeps that weapon skeleton");
    check(sq.add("/Game/plain", true), "a path without a weapon still queues");
    check(sq.pop(si) && si.sk.empty(), "a shared warm-up path carries no weapon skeleton");
}

void test_miss_cache()
{
    MissCache m;
    check(!m.is_cooling("/Game/a.A", 1.0), "an unseen path is retried immediately");
    m.record("/Game/a.A", 1.0, "SK_m86000");
    check(m.is_cooling("/Game/a.A", 1.0), "a just-recorded miss is cooling");
    check(m.is_cooling("/Game/a.A", 1.0 + kEvMissTtl - 0.001), "the preload cooldown holds for its window");
    check(!m.is_cooling("/Game/a.A", 1.0 + kEvMissTtl), "the preload cooldown ends exactly at the TTL");

    // A live shot retries earlier than a preload step, so a miss recorded while
    // the registry was warming cannot silence the session's opening shots.
    check(m.is_cooling("/Game/a.A", 1.0 + kEvMissLiveAge - 0.001, kEvMissLiveAge),
          "a live retry waits its shorter window");
    check(!m.is_cooling("/Game/a.A", 1.0 + kEvMissLiveAge, kEvMissLiveAge), "a live retry fires at the shorter window");
    check(m.is_cooling("/Game/a.A", 1.0 + kEvMissLiveAge, kEvMissTtl), "the preload cooldown is still running then");

    // Retry after expiry: a lookup that was cold during the window succeeds.
    bool loaded = false;
    for (double t = 1.0; t < 1.0 + kEvMissTtl + kEvMissLiveAge && !loaded; t += kEvMissLiveAge)
    {
        if (m.is_cooling("/Game/a.A", t, kEvMissLiveAge))
            continue;
        if (t >= 5.0)
            loaded = true; // the registry finished warming
        else
            m.record("/Game/a.A", t, "SK_m86000");
    }
    check(loaded, "a cold miss is retried and can succeed after the cooldown");

    // A hit erases the cooldown; erasing an unseen path is a no-op.
    m.record("/Game/b.B", 2.0);
    check(m.is_cooling("/Game/b.B", 2.1), "a recorded miss is cooling");
    m.erase("/Game/b.B");
    check(!m.is_cooling("/Game/b.B", 2.1), "a hit clears the cooldown");
    m.erase("/Game/never");

    // A fresh skeleton only invalidates the misses recorded for that weapon.
    MissCache sk;
    sk.record("/Game/ak.A", 1.0, "SK_AK74");
    sk.record("/Game/m860.S", 1.0, "SK_m86000");
    sk.erase_sk("");
    check(sk.size() == 2, "an empty skeleton leaves every miss in place");
    sk.erase_sk("SK_m86000");
    check(!sk.is_cooling("/Game/m860.S", 1.2), "a fresh skeleton clears that weapon's miss");
    check(sk.is_cooling("/Game/ak.A", 1.2), "other weapons keep their cooldown");

    // A world epoch or shutdown reset empties the table.
    sk.clear();
    check(sk.size() == 0 && !sk.is_cooling("/Game/ak.A", 1.2), "an epoch reset empties the cache");

    // Cap: oldest-first eviction keeps the table bounded.
    MissCache cap;
    for (int i = 0; i < (int)kEvMissCap; ++i)
        cap.record("/Game/cap" + std::to_string(i), 100.0 + i * 0.001);
    check(cap.size() == kEvMissCap, "the cache stops at its cap");
    check(cap.is_cooling("/Game/cap0", 101.0), "the oldest entry is present at the cap");
    for (int i = 0; i < 4; ++i)
        cap.record("/Game/new" + std::to_string(i), 101.5 + i * 0.5);
    check(cap.size() == kEvMissCap, "insertions past the cap do not grow it");
    check(!cap.is_cooling("/Game/cap0", 105.0), "the oldest miss is evicted first");
    check(!cap.is_cooling("/Game/cap3", 105.0), "the next oldest misses are evicted too");
    check(cap.is_cooling("/Game/cap4", 105.0), "the remaining misses survive");
    check(cap.is_cooling("/Game/new3", 105.0), "a fresh insertion is cached");

    // Re-recording an existing path refreshes its age instead of growing.
    const std::size_t before = cap.size();
    cap.record("/Game/new3", 200.0);
    check(cap.size() == before && cap.is_cooling("/Game/new3", 209.0), "a repeated miss refreshes its timestamp");
}

void test_miss_sweep()
{
    MissCache m;
    PreloadQueue q;
    // Stands in for the resolved-asset map: a path present here is already
    // served by the cache and must not be re-queued after its miss expires.
    std::set<std::string> cached;
    const std::string miss = "/Game/_Stalker_2/VFX/Weapons/MuzzleTP/NS_Missed.NS_Missed";
    const std::string hit = "/Game/_Stalker_2/VFX/Weapons/MuzzleTP/NS_Cached.NS_Cached";
    const double missAt = 5.0;

    m.record(miss, missAt, "SK_AK74");
    m.record(hit, missAt, "SK_AK74");
    check(q.add(miss, true, "SK_AK74"), "the missing preload path queues once");
    check(q.add(hit, true, "SK_AK74"), "the cached preload path queues once");
    check(!q.add(miss, true, "SK_AK74"), "the dedupe mark blocks a second queue attempt");

    auto sweep = [&](double now) {
        return m.sweep_expired(now, [&](const std::string &path) {
            if (cached.find(path) == cached.end())
                q.forget(path);
        });
    };

    check(sweep(missAt + kEvMissTtl - 0.001) == 0, "a miss inside its window is not swept");
    check(m.is_cooling(miss, missAt + kEvMissTtl - 0.001), "the miss stays suppressed for the full window");
    check(q.known(miss), "the missing path keeps its dedupe mark during the cooldown");
    check(!q.add(miss, true, "SK_AK74"), "the cooldown still blocks a duplicate queue attempt");

    // The other path loaded while cooling, so only the miss must be retried.
    cached.insert(hit);
    check(sweep(missAt + kEvMissTtl) == 2, "every expired miss is swept at the TTL boundary");
    check(!m.is_cooling(miss, missAt + kEvMissTtl), "the swept miss is no longer cooling");
    check(!q.known(miss), "the swept miss leaves the dedupe set");
    check(q.add(miss, true, "SK_AK74"), "the swept miss queues again on the next poll");
    check(q.known(hit), "an already cached path keeps its dedupe mark");
    check(!q.add(hit, true, "SK_AK74"), "an already cached path is not queued twice");

    // The re-queued item is served with the weapon it was offered for, so a
    // successful retry reports the right skeleton.
    PreloadItem it;
    bool found = false;
    while (q.pop(it))
        if (it.path == miss)
            found = it.sk == "SK_AK74";
    check(found, "the retried path pops with the weapon skeleton it was queued for");
    check(sweep(missAt + kEvMissTtl + 1.0) == 0, "an emptied cache sweeps nothing");

    // A miss swept for a path that never resolved is retried even after a much
    // longer idle gap, and erasing it does not disturb newer entries.
    MissCache gap;
    gap.record("/Game/old.O", 1.0);
    gap.record("/Game/new.N", 1.0 + kEvMissTtl);
    std::vector<std::string> expired;
    check(gap.sweep_expired(1.0 + kEvMissTtl, [&](const std::string &p) { expired.push_back(p); }) == 1,
          "only the entry past its window is swept");
    check(expired.size() == 1 && expired.front() == "/Game/old.O", "the callback sees the expired path");
    check(gap.size() == 1 && gap.is_cooling("/Game/new.N", 1.0 + kEvMissTtl + 0.001),
          "a fresh entry survives the sweep");
}

void test_preload_limits()
{
    check(preload_headroom(0, 512), "an empty root set has headroom");
    check(preload_headroom(479, 512), "one slot above the reserve still has headroom");
    check(!preload_headroom(480, 512), "the reserve is never spent on preloading");
    check(!preload_headroom(512, 512), "a full root set blocks preloading");
    check(preload_headroom(223, 256), "the reserve scales with the configured cap");
    check(!preload_headroom(224, 256), "a small cap keeps the same reserve");

    check(preload_due(1.0, 0.5), "a due preload step runs");
    check(!preload_due(1.0, 1.1), "a preload step waits for its slot");
}

void test_idle_skip()
{
    ViewState cur[4]{}, was[4]{};
    cur[0].snap = 12;
    was[0].snap = 12;
    check(idle_skip(false, false, cur, was, 1), "an unchanged snapshot skips the frame pass");
    check(!idle_skip(true, false, cur, was, 1), "a queued retry wakes the frame pass");
    check(!idle_skip(false, true, cur, was, 1), "a world epoch change wakes the frame pass");

    cur[0].snap = 13;
    check(!idle_skip(false, false, cur, was, 1), "a new snapshot sequence wakes the frame pass");

    cur[0].snap = 0;
    was[0].snap = 0;
    check(!idle_skip(false, false, cur, was, 1), "a view without a snapshot always runs the pass");

    cur[0].snap = 12;
    was[0].snap = 12;
    cur[1].snap = 5;
    was[1].snap = 4;
    check(!idle_skip(false, false, cur, was, 2), "a second view with a new snapshot wakes the pass");

    was[1].snap = 5;
    cur[1].sess = 9;
    was[1].sess = 8;
    check(!idle_skip(false, false, cur, was, 2), "a peer session change wakes the pass");

    was[1].sess = 9;
    check(idle_skip(false, false, cur, was, 2), "two settled views skip the frame pass");
    check(idle_skip(false, false, cur, was, 1), "inactive views are ignored");

    cur[0].snap = 77;
    check(idle_skip(false, false, cur, was, 0), "no received view still skips an unchanged frame pass");
    check(!idle_skip(true, false, cur, was, 0), "a queued retry wakes a pass with no received view");
    check(!idle_skip(false, true, cur, was, 0), "a world epoch change wakes a pass with no received view");
}

void test_preload_paths()
{
    check(muzzle_path("AssaultR") == "/Game/_Stalker_2/VFX/Weapons/MuzzleTP/NS_MuzzleTP_AssaultR.NS_MuzzleTP_AssaultR",
          "the muzzle system path carries the object name twice");
    check(trace_path("medium") ==
              "/Game/_Stalker_2/VFX/Weapons/a_Trace/NS_Projectile_NPC_medium.NS_Projectile_NPC_medium",
          "the tracer projectile path carries the object name twice");
    check(std::string(kSilSwitch).find("/Switches/Weapons/Silencer/") != std::string::npos,
          "the shared silencer switch is the Wwise switch asset");
    check(std::string(kSilRtpc).find("/Game_Parameters/Weapons/") != std::string::npos,
          "the silencer RTPC is the Wwise parameter asset");
    check(sil_flash_small("H") && sil_flash_small("P"), "pistol and sidearm families use the small flash");
    check(!sil_flash_small("A") && !sil_flash_small("S"), "rifles and shotguns use the medium flash");
}

// Receiver model: the same per-NPC table and rules the voice code uses, with a counter in place of
// the engine component so a stop is visible.
struct Rx
{
    wvoice::LruMap<std::string, wvoice::Playing<int>> cur{16};
    std::map<int, bool> alive;
    std::vector<int> stopped;
    int next = 1;

    void play(const std::string &nm, const std::string &path, bool stopOn)
    {
        if (stopOn)
            wvoice::stop_current(cur, nm, [&](int h) { return alive[h]; }, [&](int h) { stopped.push_back(h); });
        const int h = next++;
        alive[h] = true;
        cur.put(nm, wvoice::Playing<int>{h, wvoice::leaf(path), 0.0});
    }
    bool stop(const std::string &nm, const std::string &path)
    {
        return wvoice::stop_if_leaf(
            cur, nm, wvoice::leaf(path), [&](int h) { return alive[h]; }, [&](int h) { stopped.push_back(h); });
    }
};

void test_voice_stop()
{
    check(wvoice::leaf("Voiceover/Bandit/VO_Hello") == "VO_Hello", "the leaf token is the last path segment");
    check(wvoice::leaf("/Game/Voice/VO_Hello.VO_Hello") == "VO_Hello", "the leaf token drops the asset suffix");
    check(wvoice::leaf("VO_Solo") == "VO_Solo" && wvoice::leaf("") == "", "a bare name and an empty path are safe");

    // A stop for the line that is playing ends it.
    {
        Rx rx;
        rx.play("Npc", "Voiceover/B/VO_A", true);
        check(rx.stop("Npc", "Voiceover/B/VO_A"), "a stop for the playing line is issued");
        check(rx.stopped == std::vector<int>{1} && rx.cur.empty(), "the stopped line is forgotten");
        check(!rx.stop("Npc", "Voiceover/B/VO_A"), "a second stop for the same line is a no-op");
    }

    // One batch carries the new line B's start and the stop for the replaced line A. The map flushes in
    // key order, so the start (`,v,`) is handled before the stop (`,x,`).
    {
        std::map<std::string, double> batch;
        batch["Npc,x,Voiceover/B/VO_A"] = 0;
        batch["Npc,v,Voiceover/B/VO_B"] = 65;
        Rx rx;
        rx.play("Npc", "Voiceover/B/VO_A", true);
        for (auto &[key, n] : batch)
        {
            (void)n;
            const size_t c1 = key.find(','), c2 = key.find(',', c1 + 1);
            const std::string nm = key.substr(0, c1), kind = key.substr(c1 + 1, c2 - c1 - 1), pl = key.substr(c2 + 1);
            if (kind == "v")
                rx.play(nm, pl, true);
            else
                rx.stop(nm, pl);
        }
        const auto *cur = rx.cur.peek("Npc");
        check(cur && cur->lf == "VO_B" && rx.alive[cur->h],
              "a stop for line A in the same batch leaves line B playing");
        check(rx.stopped == std::vector<int>{1}, "only the replaced line A was stopped");
    }

    // A stop whose line has already finished and been auto-destroyed never reaches the engine.
    {
        Rx rx;
        rx.play("Npc", "Voiceover/B/VO_A", true);
        rx.alive[1] = false;
        check(!rx.stop("Npc", "Voiceover/B/VO_A"), "stopping a finished component is a no-op");
        check(rx.stopped.empty() && rx.cur.empty(), "a finished component is forgotten without a stop call");
    }

    // A new line replaces the old one only when stop handling is on.
    {
        Rx rx;
        rx.play("Npc", "Voiceover/B/VO_A", false);
        rx.play("Npc", "Voiceover/B/VO_B", false);
        check(rx.stopped.empty(), "without stop handling a new line leaves the old one alone");
        Rx on;
        on.play("Npc", "Voiceover/B/VO_A", true);
        on.play("Npc", "Voiceover/B/VO_B", true);
        check(on.stopped == std::vector<int>{1}, "with stop handling a new line ends the old one");
    }

    // Other NPCs are never touched by a stop.
    {
        Rx rx;
        rx.play("NpcA", "Voiceover/B/VO_X", true);
        rx.play("NpcB", "Voiceover/B/VO_X", true);
        rx.stop("NpcA", "Voiceover/B/VO_X");
        check(rx.cur.peek("NpcB") && !rx.cur.peek("NpcA") && rx.stopped == std::vector<int>{1},
              "a stop only ends the named NPC's line");
    }
}

void test_voice_gap_cut_own()
{
    check(wvoice::gap_cap(true, 1.0, false, true) && wvoice::gap_cap(true, 1.0, false, false),
          "without stop handling any line inside the gap is dropped");
    check(wvoice::gap_cap(true, 1.0, true, true), "the same line repeated inside the gap is dropped");
    check(!wvoice::gap_cap(true, 1.0, true, false), "a different line inside the gap passes with stop handling");
    check(!wvoice::gap_cap(true, 1.6, false, true) && !wvoice::gap_cap(false, 0.0, false, true),
          "a line past the gap or the first line passes");

    check(wvoice::cut(1.0, 4.0, 0.2), "a montage that stopped at 1 s of 4 s was cut");
    check(!wvoice::cut(3.7, 4.0, 0.2), "a montage near its length ended naturally");
    check(!wvoice::cut(3.5, 4.0, 0.2), "the blend-out and two polls count as the natural end");
    check(!wvoice::cut(1.0, 0.0, 0.2) && !wvoice::cut(-1.0, 4.0, 0.2), "unknown length or position is never a cut");

    check(wvoice::own_mute(true, true) && !wvoice::own_mute(true, false) && !wvoice::own_mute(false, true),
          "a mirrored line is muted only when the rule is on and the local copy speaks");
}

void test_voice_bounds()
{
    wvoice::LruMap<std::string, int> m(4);
    for (int i = 0; i < 10; ++i)
        m.put("k" + std::to_string(i), i);
    check(m.size() == 4, "the table never grows past its cap");
    check(!m.empty() && m.peek("k9") && m.peek("k6") && !m.peek("k5") && !m.peek("k0"),
          "going over the cap drops the oldest entries and keeps the newest");

    // Reading an entry keeps it alive; the untouched oldest one goes first.
    wvoice::LruMap<std::string, int> r(3);
    r.put("a", 1);
    r.put("b", 2);
    r.put("c", 3);
    r.find("a");
    r.put("d", 4);
    check(r.peek("a") && !r.peek("b") && r.peek("c") && r.peek("d"), "a recently read entry outlives an idle one");

    // Overwriting refreshes instead of duplicating.
    r.put("a", 10);
    check(r.size() == 3 && *r.peek("a") == 10, "overwriting an entry keeps one copy");
    r.put("e", 5);
    check(r.peek("a") && !r.peek("c"), "an overwritten entry counts as recently used");

    // A busy NPC cannot wipe the others: the table never empties on overflow.
    wvoice::LruMap<std::string, int> busy(5);
    for (int i = 0; i < 5; ++i)
        busy.put("npc" + std::to_string(i), i);
    size_t low = busy.size();
    for (int i = 0; i < 100; ++i)
    {
        busy.put("extra" + std::to_string(i), i);
        low = std::min(low, busy.size());
    }
    check(low == 5, "overflow evicts one entry at a time, never the whole table");

    int dropped = 0;
    r.prune([&](const std::string &, int &v) {
        if (v == 10)
        {
            ++dropped;
            return true;
        }
        return false;
    });
    check(dropped == 1 && !r.peek("a") && r.size() == 2, "prune removes only the selected entries");
    check(r.erase("d") && !r.erase("d") && r.size() == 1, "erase removes an entry once");
}

void test_mutant_vocal()
{
    using namespace s2m_audio_logic;
    // Table: every row has its own id, and the lookup is by the lower-cased name.
    bool distinct = true;
    for (size_t i = 0; i < kMvEvCount; ++i)
    {
        for (size_t j = i + 1; j < kMvEvCount; ++j)
            if (kMvEvs[i].id == kMvEvs[j].id)
                distinct = false;
        if (mv_find(kMvEvs[i].id) != static_cast<int>(i))
            distinct = false;
    }
    check(distinct, "every vocal row is found by its own id and no two rows share an id");
    check(ak_fnv1("SFX_Foo_Bar") == ak_fnv1("sfx_foo_bar"), "the event id ignores the name's case");
    const int sc = mv_find(ak_fnv1("SFX_Bloodsucker_Scream_Combat"));
    check(sc >= 0 && kMvEvs[sc].cls == kMvScream, "the bloodsucker combat scream is a relayed scream");
    check(mv_find(ak_fnv1("SFX_Bloodsucker_Step")) < 0 && mv_find(ak_fnv1("SFX_Bloodsucker_Breathing_Start")) < 0,
          "footsteps and breathing loops are not relayed");
    check(mv_find(0) < 0, "an unknown id is not relayed");

    // Rate gate: one actor repeating one vocal is cut, other pairs pass, the window reopens.
    MvGate g(8);
    check(g.allow(100, 1, 10.0), "the first vocal of an actor passes");
    check(!g.allow(100, 1, 10.5), "the same actor and vocal inside the gap is dropped");
    check(g.allow(100, 2, 10.5), "another vocal of the same actor passes");
    check(g.allow(200, 1, 10.5), "the same vocal of another actor passes");
    check(g.allow(100, 1, 10.9), "the pair passes again once the gap has run out");
    check(g.allow(100, 1, 5.0), "a clock that went backwards never blocks");
    MvGate small(2);
    for (uint32_t i = 1; i <= 50; ++i)
        small.allow(i, 0, 1.0);
    check(small.allow(1, 0, 1.1), "the gate table is bounded and forgets the oldest pairs");

    // Wire form.
    std::string wire;
    mv_encode(wire, MvWire{3, 2147457419u, 7});
    mv_encode(wire, MvWire{1, 12, 8});
    check(wire == "3,2147457419,7;1,12,8", "entries are joined with a semicolon");
    MvWire w;
    check(mv_decode("3,2147457419,7", w) && w.ev == 3 && w.nm == 2147457419u && w.seq == 7, "a token round-trips");
    check(!mv_decode("", w) && !mv_decode("1,2", w) && !mv_decode("1,2,3,4", w) && !mv_decode("a,2,3", w) &&
              !mv_decode("1,-2,3", w) && !mv_decode("1,2,", w) && !mv_decode(",2,3", w),
          "malformed tokens are rejected");
    check(!mv_decode("1,0,3", w) && !mv_decode("1,2,0", w), "a zero actor or a zero sequence is rejected");
    check(!mv_decode((std::to_string(kMvEvCount) + ",2,3").c_str(), w) &&
              mv_decode((std::to_string(kMvEvCount - 1) + ",2,3").c_str(), w),
          "an event index past the table is rejected");
    check(!mv_decode("1,4294967296,3", w) && !mv_decode("1,2,99999999999", w), "an oversize number is rejected");

    // Receiver sequence rule.
    uint32_t last = 0;
    double rxAt = -100;
    check(mv_seq_accept(last, rxAt, 5, 1.0) && last == 5, "a new sequence plays");
    check(!mv_seq_accept(last, rxAt, 5, 1.1) && !mv_seq_accept(last, rxAt, 4, 1.1),
          "a repeated or older sequence inside the window does not play again");
    check(mv_seq_accept(last, rxAt, 6, 1.2), "the next sequence plays");
    check(!mv_seq_accept(last, rxAt, 1, 2.0), "a sequence that goes back inside two seconds is a stale repeat");
    check(mv_seq_accept(last, rxAt, 1, 4.0) && last == 1, "a sequence that goes back after a quiet spell is a restart");
    check(!mv_seq_accept(last, rxAt, 0, 9.0), "a zero sequence never plays");

    // Duplicate check against the copy's own sound.
    check(!mv_native_heard(0, 5000), "no native post means the mirrored vocal plays");
    check(mv_native_heard(4000, 5000), "a native post a second ago counts as already heard");
    check(!mv_native_heard(1000, 5000), "an old native post does not mute a new vocal");
    check(!mv_native_heard(6000, 5000), "a native tick from the future never mutes");

    check(mv_actor_nm("BP_AI_Bloodsucker_C_2147457419") == 2147457419u && mv_actor_nm("BP_AI_Bloodsucker_C") == 0 &&
              mv_actor_nm("nounderscore") == 0 && mv_actor_nm("BP_AI_X_C_99999999999") == 0,
          "the actor id is the trailing number of the name");
    const std::vector<std::string> f = mv_folders("Bloodsucker");
    check(f.size() == 4 && f[0] == "Bloodsucker/Bloodsucker_Voice" && f[1] == "Bloodsucker/Bloodsucker_SFX/Voice",
          "the asset folders are tried voice folder first");
}
} // namespace

int main()
{
    test_flush();
    test_ply_names();
    test_preload_queue();
    test_miss_cache();
    test_miss_sweep();
    test_preload_limits();
    test_idle_skip();
    test_preload_paths();
    test_voice_stop();
    test_voice_gap_cut_own();
    test_voice_bounds();
    test_mutant_vocal();
    std::printf("wshot: %d ok, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
