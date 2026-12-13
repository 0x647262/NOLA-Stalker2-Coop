// Fuzz target for the NPC binary transport (s2r_bin.h), the snapshot text codec, and small text parsers.
// Replay mode (FUZZ_REPLAY) runs --selftest, a bounded random stress pass, and each corpus file.
#include "../../src/nola_parse.h"
#include "../../src/s2m_equip_parse.h"
#include "../../src/s2r_bin.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace s2r::bin;

constexpr size_t kMaxInput = 64u * 1024u;

[[noreturn]] void invariant(const char *what)
{
    std::fprintf(stderr, "invariant violated: %s\n", what);
    std::abort();
}

// Deterministic byte cursor: reads past the end yield zero, so every input builds a valid snapshot.
struct Cursor
{
    std::string_view s;
    size_t i = 0;
    uint8_t u8()
    {
        return i < s.size() ? static_cast<uint8_t>(s[i++]) : 0;
    }
    uint16_t u16()
    {
        const uint16_t lo = u8();
        return static_cast<uint16_t>(lo | (static_cast<uint16_t>(u8()) << 8));
    }
    uint32_t u32()
    {
        const uint32_t lo = u16();
        return lo | (static_cast<uint32_t>(u16()) << 16);
    }
};

constexpr const char *kSid[] = {"Bandit_Novice_01", "Zombie_Bloodsucker", "Stalker_Duty_02", "Mutant_Dog_Pack"};

// Extra sections (montage, weapon, bullet, cover, look, nu, lost) follow the keyframes; one gate bit per section.
void add_extras(Cursor &c, NpcSnapshot &snap)
{
    constexpr const char *kPath[] = {"bw/fire_a", "bw/fire_b", "wd/reload"};
    const uint8_t gate = c.u8();
    const auto uid = [&](uint8_t r) {
        const int32_t mag = static_cast<int32_t>(100 + (r & 0x7fu) % 9);
        return (r & 0x80u) ? -mag : mag;
    };
    if (gate & 0x01)
    {
        const size_t cnt = c.u8() % 4;
        for (size_t k = 0; k < cnt; ++k)
        {
            MontageRec m;
            m.uid = uid(c.u8());
            m.kind = static_cast<uint8_t>(c.u8() & 3u);
            m.seq = static_cast<int32_t>(c.u32());
            m.pos_ms = static_cast<int32_t>(c.u32());
            m.rate_milli = static_cast<int16_t>(c.u16());
            m.has_rate = (c.u8() & 1) != 0;
            m.is_retransmit = (c.u8() & 1) != 0;
            m.loop_hold = (c.u8() & 1) != 0;
            const size_t nx = c.u8() % 40; // encoder caps the list at 32
            for (size_t q = 0; q < nx; ++q)
                m.nx.push_back(static_cast<int8_t>(c.u8()));
            m.path = kPath[c.u8() % 3];
            snap.montages.push_back(std::move(m));
        }
    }
    if (gate & 0x02)
    {
        const size_t cnt = c.u8() % 4;
        for (size_t k = 0; k < cnt; ++k)
        {
            WeaponRec w;
            w.uid = uid(c.u8());
            const size_t si = c.u8() % 5; // index 4 is the empty ("-") sid
            w.sid = si < 4 ? kSid[si] : "";
            snap.weapons.push_back(std::move(w));
        }
    }
    if (gate & 0x04)
    {
        const size_t cnt = c.u8() % 4;
        for (size_t k = 0; k < cnt; ++k)
        {
            BulletRec b;
            b.uid = uid(c.u8());
            b.seq = static_cast<int32_t>(c.u32());
            b.age_ms = c.u16();
            b.sx = static_cast<int32_t>(c.u32());
            b.sy = static_cast<int32_t>(c.u32());
            b.sz = static_cast<int32_t>(c.u32());
            b.f = static_cast<int16_t>(c.u16());
            b.n = static_cast<uint8_t>(1 + c.u8() % 12); // decoder accepts 1..12; d holds 12 triplets
            for (auto &v : b.d)
                v = static_cast<int32_t>(c.u32());
            snap.bullets.push_back(std::move(b));
        }
    }
    if (gate & 0x08)
    {
        const size_t cnt = c.u8() % 3;
        for (size_t k = 0; k < cnt; ++k)
        {
            CoverRec cv;
            cv.uid = uid(c.u8());
            cv.pp = static_cast<int16_t>(c.u16());
            cv.pv = static_cast<int16_t>(c.u16());
            for (auto &b : cv.raw)
                b = c.u8();
            snap.covers.push_back(cv);
        }
    }
    if (gate & 0x10)
    {
        const size_t cnt = c.u8() % 3;
        for (size_t k = 0; k < cnt; ++k)
        {
            LookRec lr;
            lr.uid = uid(c.u8());
            lr.look = kSid[c.u8() % 4];
            lr.look_id = c.u16();
            snap.looks.push_back(std::move(lr));
        }
    }
    if (gate & 0x20)
    {
        const size_t cnt = c.u8() % 3;
        for (size_t k = 0; k < cnt; ++k)
        {
            NuRec nu;
            nu.uid = uid(c.u8());
            nu.has_qg = (c.u8() & 1) != 0;
            nu.view_mask = c.u8();
            for (auto &b : nu.qg)
                b = c.u8();
            snap.nu.push_back(nu);
        }
    }
    if (gate & 0x40)
    {
        const size_t cnt = c.u16() % 300; // encoder caps the lost list at 256
        for (size_t k = 0; k < cnt; ++k)
            snap.lost_uids.push_back(uid(c.u8()));
    }
    if (gate & 0x80)
    {
        const size_t cnt = c.u8() % 5;
        for (size_t k = 0; k < cnt; ++k)
        {
            HitReactRec hr;
            hr.uid = uid(c.u8());
            hr.seq = static_cast<uint16_t>(1u + (c.u16() % 65000u));
            hr.part = c.u8();
            hr.dir_cdeg = static_cast<int16_t>(c.u16());
            hr.v_cdeg = static_cast<int16_t>(c.u16());
            snap.hits.push_back(hr);
        }
    }
}

NpcSnapshot build_snapshot(Cursor &c, int frame)
{
    NpcSnapshot snap;
    snap.host_ms = 100000 + frame * 1000;
    snap.has_radius = (c.u8() & 1) != 0;
    snap.host_r = c.u16();
    snap.hp_scale = 1 + c.u8();
    const size_t n = c.u8() % 9;
    for (size_t k = 0; k < n; ++k)
    {
        NpcState s;
        s.uid = ((k & 1u) != 0 && (c.u8() & 1u) != 0) ? -static_cast<int32_t>(100 + k) : static_cast<int32_t>(100 + k);
        s.pid = 7;
        s.nm = std::to_string(100000 + static_cast<int>(k));
        s.x = static_cast<int16_t>(c.u16()) * 16;
        s.y = static_cast<int16_t>(c.u16()) * 16;
        s.zg = static_cast<int16_t>(c.u16());
        s.yaw_q = quantize_yaw(static_cast<double>(c.u16() % 36000) / 100.0);
        s.vx = static_cast<int16_t>(c.u16());
        s.vy = static_cast<int16_t>(c.u16());
        s.vz = static_cast<int16_t>(c.u16());
        const uint8_t fb = c.u8();
        s.fl = (fb & (kFlAlive | kFlAim)) | ((fb & 0x80u) ? kFlSeat : 0u);
        s.hp = c.u16();
        s.eq = static_cast<int8_t>(c.u8() % 5) - 1;
        s.ls = static_cast<uint8_t>(c.u8() % 4);
        s.cb = c.u32();
        s.sid = kSid[c.u8() % 4];
        if (fb & 0x40u)
            s.nsid = kSid[c.u8() % 4];
        s.has_qg = (c.u8() & 1) != 0;
        for (auto &b : s.qg)
            b = c.u8();
        snap.npcs.push_back(std::move(s));
    }
    add_extras(c, snap);
    return snap;
}

// Every packet the encoder emits must be accepted by a decoder fed in the same order.
void op_encode_roundtrip(std::string_view in)
{
    Cursor c{in};
    StrInterner interner;
    RecipientEncoder enc;
    StrTable tab;
    NpcBinDecoder dec;
    for (int frame = 0; frame < 2; ++frame)
    {
        const NpcSnapshot snap = build_snapshot(c, frame);
        std::vector<std::string> p0, p1, p2;
        enc.encode(snap, interner, 0, 0, 0, 1.0 + frame, p0, p1, p2);
        for (const auto *lane : {&p0, &p1, &p2})
            for (const auto &d : *lane)
            {
                uint8_t t = 0;
                if (!is_bin_pkt(d, t))
                    continue;
                if (t == kTypeStr)
                {
                    if (!tab.feed_defs(d))
                        invariant("encoder string defs rejected by decoder");
                }
                else if (!dec.feed(d, tab, 1.0 + frame))
                    invariant("encoder NPCB packet rejected by decoder");
            }
    }
}

void op_datagrams(std::string_view in)
{
    StrTable tab;
    NpcBinDecoder dec;
    size_t pos = 0;
    while (pos < in.size())
    {
        const size_t n = std::min<size_t>(static_cast<uint8_t>(in[pos]), in.size() - pos - 1);
        const std::string_view dg = in.substr(pos + 1, n);
        pos += 1 + n;
        uint8_t t = 0;
        if (!is_bin_pkt(dg, t))
            continue;
        (void)npcb_lane(dg);
        (void)is_str_request(dg);
        if (t == kTypeStr)
            (void)tab.feed_defs(dg);
        else
            (void)dec.feed(dg, tab, 1.0);
    }
    for (int32_t uid = 100; uid < 108; ++uid)
        (void)dec.find(uid);
}

void op_snapshot_text(std::string_view in)
{
    NpcSnapshot out;
    if (deserialize_snapshot(in, out))
        (void)serialize_snapshot(out);
}

void op_parsers(std::string_view in)
{
    const size_t at = in.empty() ? 0 : static_cast<uint8_t>(in[0]) % (in.size() + 1);
    const std::string_view a = in.substr(0, at), b = in.substr(at);
    int32_t i32 = 0;
    uint32_t u32 = 0;
    int64_t i64 = 0;
    (void)parse_i32_sv(a, i32);
    (void)parse_u32_sv(a, u32, 16);
    (void)parse_i64_sv(a, i64);
    (void)is_u32_digits(a, u32);
    NpcSnapshot snap;
    parse_nn_nl(a, b, snap);

    int rows = 0;
    s2m_equip::parse(in, [&](const auto &row) {
        ++rows;
        (void)row;
    });

    int64_t l = 0;
    int32_t m = 0;
    double d = 0.0;
    (void)nola::parse_i64(a, l);
    (void)nola::parse_i32(b, m);
    (void)nola::parse_f64(a, d);
}

int fuzz_one(const uint8_t *data, size_t size)
{
    if (size == 0 || size > kMaxInput)
        return 0;
    const uint8_t mode = data[0];
    const std::string_view in(reinterpret_cast<const char *>(data + 1), size - 1);
    switch (mode % 4)
    {
    case 0:
        op_encode_roundtrip(in);
        break;
    case 1:
        op_datagrams(in);
        break;
    case 2:
        op_snapshot_text(in);
        break;
    default:
        op_parsers(in);
        break;
    }
    return 0;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return fuzz_one(data, size);
}

#ifdef FUZZ_REPLAY
static bool replay_file(const std::filesystem::path &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    fuzz_one(reinterpret_cast<const uint8_t *>(b.data()), b.size());
    return true;
}

// ---- Encoder wire pin ------------------------------------------------------------------------------------------
// A scripted three-recipient session whose every emitted datagram is folded into one digest. The expected values were
// captured before the encoder's scratch state was flattened, so they pin the exact wire bytes (record order, string
// definition order, presence and despawn lists, chunking) across that change.
struct Lcg
{
    uint32_t s;
    uint32_t next()
    {
        s = s * 1664525u + 1013904223u;
        return s >> 8;
    }
    uint32_t below(uint32_t n)
    {
        return n ? next() % n : 0;
    }
};

struct WireDigest
{
    uint64_t h = 14695981039346656037ULL;
    uint64_t dgs = 0;
    uint64_t bytes = 0;
    void add(const std::vector<std::string> &lane, uint8_t tag)
    {
        for (const auto &d : lane)
        {
            const uint32_t n = static_cast<uint32_t>(d.size());
            const uint8_t hdr[5] = {tag, static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8),
                                    static_cast<uint8_t>(n >> 16), static_cast<uint8_t>(n >> 24)};
            h = fnv1a_bytes(hdr, sizeof hdr, h);
            h = fnv1a_bytes(d.data(), d.size(), h);
            ++dgs;
            bytes += d.size();
        }
    }
};

struct ScenarioResult
{
    WireDigest wire;
    uint64_t stats = 0; // folded RecipientEncoder::Stats of every recipient
    RecipientEncoder::Stats total;
};

ScenarioResult run_encoder_scenario()
{
    constexpr const char *kSids[] = {"Bandit_Novice_01", "Zombie_Bloodsucker", "Stalker_Duty_02", "Mutant_Dog_Pack",
                                     "Snork_Alpha",      "Boar_Hunter",        "Pseudogiant_01",  "Controller_Boss",
                                     "Monolith_Heavy",   "Loner_Scout",        "Mercenary_AK",    "Freedom_Sniper"};
    constexpr const char *kNames[] = {"Alpha_Scout", "Dog_Leader", "Snork_7"};
    constexpr const char *kPaths[] = {"bw/fire_a", "bw/fire_b", "wd/reload", "wd/aim", "hit/stagger"};
    constexpr int kNpcs = 48, kFrames = 160;
    constexpr double kRecv[3][3] = {{0, 0, 0}, {6000, 0, 0}, {-9000, 3000, 0}};
    constexpr size_t kMtu[3] = {kMtuSafe, kMtuSafe, 380};

    struct Actor
    {
        NpcState st;
        int kind = 0;
        int leave_at = 0, back_at = 0, die_at = 0;
    };
    Lcg rng{0x51ed270bu};
    std::vector<Actor> pop(kNpcs);
    for (int i = 0; i < kNpcs; ++i)
    {
        Actor &a = pop[static_cast<size_t>(i)];
        NpcState &s = a.st;
        a.kind = i % 6;
        a.leave_at = 30 + i;
        a.back_at = 52 + i;
        a.die_at = 40 + i;
        s.uid = 200 + i;
        s.pid = i % 4;
        s.nm = (i % 3 == 0) ? std::string(kNames[static_cast<size_t>(i / 3) % 3]) : std::to_string(100000 + i);
        s.x = static_cast<int32_t>(rng.below(30000)) - 15000;
        s.y = static_cast<int32_t>(rng.below(30000)) - 15000;
        s.zg = static_cast<int32_t>(rng.below(400)) - 200;
        s.yaw_q = static_cast<uint16_t>(rng.below(65536));
        s.fl = kFlAlive | ((i % 4 == 1) ? kFlAim : 0u);
        s.hp = static_cast<uint16_t>(5000 + rng.below(5000));
        s.lk = rng.below(0x10000);
        s.sid = kSids[static_cast<size_t>(i) % 12];
        if (i % 5 == 0)
            s.nsid = kSids[static_cast<size_t>(i + 3) % 12];
        s.ext = (i % 2) == 0;
        if (s.ext)
        {
            s.eq = static_cast<int8_t>(i % 5) - 1;
            s.ls = static_cast<uint8_t>(i % 4);
            s.cb = rng.below(1u << 16);
            s.bs = static_cast<int32_t>(i);
            s.ws = static_cast<int32_t>(i * 3);
            s.fx = s.x + 100;
            s.fy = s.y - 100;
            s.fz = s.zg;
        }
        if (i % 7 == 0)
        {
            s.has_qg = true;
            for (auto &b : s.qg)
                b = static_cast<uint8_t>(rng.below(256));
        }
        s.view_mask = (a.kind == 1) ? 0x01u : (i % 9 == 0) ? 0x06u : 0xFFu;
        if (a.kind == 0 || a.kind == 4)
        {
            s.vx = static_cast<int16_t>(rng.below(400)) - 200;
            s.vy = static_cast<int16_t>(rng.below(400)) - 200;
        }
        if (a.kind == 3)
        {
            s.fl = 0;
            s.settled = true;
        }
    }

    StrInterner interner;
    RecipientEncoder encs[3];
    std::unordered_map<int32_t, std::string> look_cache;
    ScenarioResult res;

    for (int f = 0; f < kFrames; ++f)
    {
        const double now = 100.0 + f * 0.25;
        NpcSnapshot snap;
        snap.host_ms = 100000 + static_cast<int64_t>(f) * 250;
        snap.has_radius = true;
        snap.host_r = 12000.0;
        snap.hp_scale = 10000;
        snap.join_wake_epoch = f >= 90 ? 7u : 0u;

        for (int i = 0; i < kNpcs; ++i)
        {
            Actor &a = pop[static_cast<size_t>(i)];
            NpcState &s = a.st;
            if (a.kind == 5 && f >= a.leave_at && f < a.back_at)
            {
                if (f == a.leave_at && (i % 2) == 0)
                    snap.lost_uids.push_back(s.uid);
                continue;
            }
            if (a.kind == 0 || a.kind == 4)
            {
                s.x += s.vx / 4;
                s.y += s.vy / 4;
                s.yaw_q = static_cast<uint16_t>(s.yaw_q + 300u);
                if (f % 17 == 0)
                    s.hp = static_cast<uint16_t>(s.hp - 40u);
                if (a.kind == 4 && f % 7 == 0)
                    s.fl ^= kFlShoot;
                if (a.kind == 4 && f % 5 == 0)
                    s.cb += 0x100u;
            }
            if (a.kind == 2)
            {
                if (f == a.die_at)
                {
                    s.fl &= ~kFlAlive;
                    s.vx = 30;
                    s.vy = -20;
                }
                if (f > a.die_at && f < a.die_at + 8)
                {
                    s.x += s.vx / 4;
                    s.y += s.vy / 4;
                }
                if (f == a.die_at + 8)
                {
                    s.vx = 0;
                    s.vy = 0;
                }
                if (f == a.die_at + 20)
                    s.settled = true;
            }
            if (a.kind == 5 && f == a.back_at)
                s.x += 2000; // reappears elsewhere
            snap.npcs.push_back(s);
        }

        const int au = 200 + f % kNpcs;
        if (f % 9 == 3)
        {
            BulletRec b;
            b.uid = au;
            b.seq = f;
            b.age_ms = static_cast<uint16_t>(f * 3);
            b.sx = f * 10;
            b.sy = -f * 10;
            b.sz = f;
            b.f = static_cast<int16_t>(f);
            b.n = static_cast<uint8_t>(1 + f % 12);
            for (size_t q = 0; q < b.d.size(); ++q)
                b.d[q] = static_cast<int32_t>(q * 7u + static_cast<uint32_t>(f));
            snap.bullets.push_back(b);
        }
        if (f % 6 == 1)
        {
            MontageRec m;
            m.uid = au;
            m.kind = static_cast<uint8_t>(f % 3);
            m.seq = f;
            m.pos_ms = f * 10;
            m.rate_milli = static_cast<int16_t>(900 + f);
            m.has_rate = (f % 2) != 0;
            m.is_retransmit = (f % 4) == 1;
            m.loop_hold = (f % 5) == 0;
            for (int q = 0; q < f % 5; ++q)
                m.nx.push_back(static_cast<int8_t>(q - 2));
            m.path = kPaths[static_cast<size_t>(f) % 5];
            snap.montages.push_back(std::move(m));
        }
        if (f % 11 == 2)
        {
            WeaponRec w;
            w.uid = au;
            w.sid = (f % 3 == 0) ? std::string() : std::string(kSids[static_cast<size_t>(f) % 12]);
            snap.weapons.push_back(std::move(w));
        }
        if (f % 13 == 4)
        {
            LookRec l;
            l.uid = au;
            l.look = kSids[static_cast<size_t>(f + 5) % 12];
            snap.looks.push_back(std::move(l));
        }
        if (f % 10 == 5)
        {
            CoverRec c;
            c.uid = au;
            c.pp = static_cast<int16_t>(f);
            c.pv = static_cast<int16_t>(-f);
            for (size_t q = 0; q < c.raw.size(); ++q)
                c.raw[q] = static_cast<uint8_t>(q + static_cast<size_t>(f));
            snap.covers.push_back(c);
        }
        if (f % 25 == 0)
        {
            for (int k = 0; k < 2; ++k)
            {
                NuRec nu;
                nu.uid = 200 + (f + k * 5) % kNpcs;
                nu.has_qg = k == 0;
                nu.view_mask = k == 0 ? 0x01u : 0xFFu;
                for (auto &b : nu.qg)
                    b = static_cast<uint8_t>(f + k);
                snap.nu.push_back(nu);
            }
        }
        if (f % 8 == 6)
        {
            HitReactRec hr;
            hr.uid = au;
            hr.seq = static_cast<uint16_t>(f + 1);
            hr.part = static_cast<uint8_t>(f % 7);
            hr.dir_cdeg = static_cast<int16_t>(f * 11);
            hr.v_cdeg = static_cast<int16_t>(f * 5);
            snap.hits.push_back(hr);
        }

        if (f == 110) // pushes the interner to its rollover headroom so the next tick starts a new epoch
            for (int k = 0; k < 65400; ++k)
                interner.intern("junk" + std::to_string(k));

        SharedSnapCache cache;
        prepare_shared_snap(snap, interner, cache, &look_cache);
        update_look_cache(look_cache, snap);

        for (size_t r = 0; r < 3; ++r)
        {
            if (f == 20 || f == 70 || f == 130)
            {
                std::string req = "S2";
                req.push_back(static_cast<char>(kProtoVer));
                req.push_back(static_cast<char>(kTypeStr));
                BufW w(req);
                w.u8(kBinVer);
                w.u8(kStrFlagReq);
                w.u16(interner.epoch());
                const uint16_t ids[] = {1, 2, 3, 5000, 0, 65535, 40};
                w.u16(static_cast<uint16_t>(std::size(ids)));
                for (uint16_t id : ids)
                    w.u16(id);
                (void)encs[r].str_peer.on_request(req);
            }
            std::vector<std::string> p0, p1, p2;
            encs[r].encode_shared(cache, static_cast<int>(r), interner, kRecv[r][0], kRecv[r][1], kRecv[r][2], now, p0,
                                  p1, p2, kMtu[r]);
            res.wire.add(p0, 0);
            res.wire.add(p1, 1);
            res.wire.add(p2, 2);
        }
    }
    for (const auto &e : encs)
    {
        const auto &st = e.stats;
        res.total.npcs_key += st.npcs_key;
        res.total.npcs_delta += st.npcs_delta;
        res.total.npcs_skipped += st.npcs_skipped;
        res.total.npcs_sleep_skip += st.npcs_sleep_skip;
        res.total.npcs_settled_skip += st.npcs_settled_skip;
        res.total.wakes += st.wakes;
        res.total.despawns += st.despawns;
        for (uint64_t v :
             {st.ticks, st.npcs_key, st.npcs_delta, st.npcs_skipped, st.npcs_sleep_skip, st.npcs_settled_skip, st.wakes,
              st.despawns, st.p0_dgs, st.p1_dgs, st.p2_dgs, st.p0_bytes, st.p1_bytes, st.p2_bytes})
            res.stats = fnv1a_bytes(&v, sizeof v, res.stats ? res.stats : 14695981039346656037ULL);
    }
    return res;
}

// The presence and despawn lists follow the iteration order of the encoder's uid sets, which depends on how big each
// set was when it was built. A population that swings from hundreds of NPCs to a couple dozen makes any reuse of those
// sets across ticks show up as different bytes.
uint64_t run_population_swing_digest()
{
    StrInterner interner;
    RecipientEncoder enc;
    uint64_t h = 14695981039346656037ULL;
    for (int f = 0; f < 6; ++f)
    {
        NpcSnapshot snap;
        snap.host_ms = 1000 + f * 100;
        snap.has_radius = true;
        snap.host_r = 12000;
        const int n = f < 2 ? 700 : 24 - f;
        for (int i = 0; i < n; ++i)
        {
            NpcState s;
            s.uid = 1000 + i * 7;
            s.fl = kFlAlive;
            s.x = i * 10;
            s.sid = "Sid";
            snap.npcs.push_back(s);
        }
        std::vector<std::string> p0, p1, p2;
        enc.encode(snap, interner, 0, 0, 0, 10.0 + f * 1.5, p0, p1, p2);
        for (const auto *lane : {&p0, &p1, &p2})
            for (const auto &d : *lane)
                h = fnv1a_bytes(d.data(), d.size(), h);
    }
    return h;
}

// Drives string definitions straight through StrPeerState with ids across the whole 16-bit range.
WireDigest run_str_peer_scenario()
{
    StrInterner interner;
    for (int k = 0; k < 60010; ++k)
        interner.intern("str" + std::to_string(k));
    WireDigest d;
    StrPeerState ps;
    ps.sync_epoch(interner.epoch());
    for (int round = 0; round < 6; ++round)
    {
        ps.note_used(59990, true);
        ps.note_used(59990, true);
        ps.note_used(60001, false);
        ps.note_used(1, true);
        ps.note_used(1, false); // an id requested on both lanes is defined on both
        ps.note_used(300, false);
        ps.note_used(0, true);
        ps.note_used(static_cast<uint16_t>(round + 2), (round & 1) != 0);
        if (round == 3)
        {
            std::string req = "S2";
            req.push_back(static_cast<char>(kProtoVer));
            req.push_back(static_cast<char>(kTypeStr));
            BufW w(req);
            w.u8(kBinVer);
            w.u8(kStrFlagReq);
            w.u16(interner.epoch());
            const uint16_t ids[] = {59990, 1, 7, 65000, 0, 7};
            w.u16(static_cast<uint16_t>(std::size(ids)));
            for (uint16_t id : ids)
                w.u16(id);
            (void)ps.on_request(req);
        }
        std::vector<std::string> p0, p1;
        ps.flush_defs(interner, p0, p1, round == 5 ? 200 : kMtuSafe);
        d.add(p0, 0);
        d.add(p1, 1);
    }
    return d;
}

// ---- Decoder bounds -------------------------------------------------------------------------------------------
std::string npcb_header(uint8_t pkt_fl, uint32_t seq, uint16_t nc = 0, uint16_t dc = 0)
{
    std::string d = "S2";
    d.push_back(static_cast<char>(kProtoVer));
    d.push_back(static_cast<char>(kTypeNpcB));
    BufW w(d);
    w.u8(kBinVer);
    w.u8(pkt_fl);
    w.u16(1);
    w.u32(seq);
    w.i64(5000);
    w.u16(nc);
    w.u16(dc);
    return d;
}

std::string str_defs_dg(std::initializer_list<std::pair<uint16_t, const char *>> defs)
{
    std::string d = "S2";
    d.push_back(static_cast<char>(kProtoVer));
    d.push_back(static_cast<char>(kTypeStr));
    BufW w(d);
    w.u8(kBinVer);
    w.u8(kStrFlagDefs);
    w.u16(1);
    w.u16(static_cast<uint16_t>(defs.size()));
    for (const auto &[id, text] : defs)
    {
        w.u16(id);
        w.u16(static_cast<uint16_t>(std::strlen(text)));
        w.bytes(text, std::strlen(text));
    }
    return d;
}

void sec_montage(std::string &d, int32_t uid, uint16_t path_id)
{
    BufW w(d);
    w.u8(kSecMontage);
    w.i32(uid);
    w.u8(0);
    w.i32(1);
    w.i32(2);
    w.i16(0);
    w.u16(path_id);
    w.u8(0);
}
void sec_weapon(std::string &d, int32_t uid, uint16_t sid_id)
{
    BufW w(d);
    w.u8(kSecWeapon);
    w.i32(uid);
    w.u16(sid_id);
}
void sec_bullet(std::string &d, int32_t uid)
{
    BufW w(d);
    w.u8(kSecBullet);
    w.i32(uid);
    w.i32(1);
    w.u16(10);
    w.i32(1);
    w.i32(2);
    w.i32(3);
    w.i16(4);
    w.u8(1);
    for (int q = 0; q < 3; ++q)
        w.i32(q);
}
void sec_cover(std::string &d, int32_t uid)
{
    BufW w(d);
    w.u8(kSecCover);
    w.i32(uid);
    w.i16(1);
    w.i16(2);
    const std::string raw(160, 'c');
    w.bytes(raw.data(), raw.size());
}
void sec_look(std::string &d, int32_t uid, uint16_t look_id)
{
    BufW w(d);
    w.u8(kSecLook);
    w.i32(uid);
    w.u16(look_id);
}
void sec_nu(std::string &d, uint16_t cnt, int32_t first_uid, size_t present = SIZE_MAX)
{
    BufW w(d);
    w.u8(kSecNu);
    w.u16(cnt);
    for (size_t q = 0; q < (std::min)(present, static_cast<size_t>(cnt)); ++q)
    {
        w.i32(first_uid + static_cast<int32_t>(q));
        w.u8(0);
    }
}
void sec_lost(std::string &d, uint16_t cnt, int32_t first_uid, size_t present = SIZE_MAX)
{
    BufW w(d);
    w.u8(kSecLost);
    w.u16(cnt);
    for (size_t q = 0; q < (std::min)(present, static_cast<size_t>(cnt)); ++q)
        w.i32(first_uid + static_cast<int32_t>(q));
}
void sec_hit(std::string &d, int32_t uid)
{
    BufW w(d);
    w.u8(kSecHitReact);
    w.i32(uid);
    w.u16(1);
    w.u8(2);
    w.i16(3);
    w.i16(4);
}

int decoder_bounds_selftest()
{
    int bad = 0;
    auto check = [&](bool ok, const char *name) {
        std::printf("%s npcb %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok)
            ++bad;
    };
    constexpr int32_t kCap = static_cast<int32_t>(kMaxExtraVecCap);
    using Reject = NpcBinDecoder::Reject;

    struct Kind
    {
        const char *name;
        bool unresolved;                         // the record names a string id the table does not hold yet
        void (*add)(std::string &, int32_t uid); // appends one record keyed by uid
    };
    const Kind kinds[] = {
        {"montage", false, [](std::string &d, int32_t uid) { sec_montage(d, uid, 1); }},
        {"weapon with no sid", false, [](std::string &d, int32_t uid) { sec_weapon(d, uid, 0); }},
        {"weapon", false, [](std::string &d, int32_t uid) { sec_weapon(d, uid, 1); }},
        {"weapon awaiting its sid", true, [](std::string &d, int32_t uid) { sec_weapon(d, uid, 98); }},
        {"bullet", false, [](std::string &d, int32_t uid) { sec_bullet(d, uid); }},
        {"cover", false, [](std::string &d, int32_t uid) { sec_cover(d, uid); }},
        {"look", false, [](std::string &d, int32_t uid) { sec_look(d, uid, 1); }},
        {"look awaiting its text", true, [](std::string &d, int32_t uid) { sec_look(d, uid, 98); }},
        {"nu", false, [](std::string &d, int32_t uid) { sec_nu(d, 1, uid); }},
        {"lost", false, [](std::string &d, int32_t uid) { sec_lost(d, 1, uid); }},
        {"hit react", false, [](std::string &d, int32_t uid) { sec_hit(d, uid); }},
    };

    for (const Kind &k : kinds)
    {
        StrTable tab;
        tab.feed_defs(str_defs_dg({{1, "bw/fire_a"}}));
        NpcBinDecoder dec;
        uint32_t seq = 1;
        auto datagram = [&](int32_t first_uid, int n) {
            std::string d = npcb_header(kPktHasExtra, seq++);
            for (int q = 0; q < n; ++q)
                k.add(d, first_uid + q);
            d.push_back(static_cast<char>(kSecEnd));
            return d;
        };
        const std::string full = datagram(1000, kCap);
        const bool full_ok = dec.feed(full, tab, 1.0) && dec.last_reject() == Reject::none;
        const bool over_rejected = !dec.feed(datagram(5000, 1), tab, 1.0) && dec.last_reject() == Reject::over_cap;
        // A record for a uid already queued adds nothing, so it is not over the cap.
        const bool dup_ok = !k.unresolved || dec.feed(datagram(1000, 1), tab, 1.0);
        if (k.unresolved)
        {
            tab.feed_defs(str_defs_dg({{98, "late_text"}}));
            dec.resolve_pending(tab);
        }
        BinDeltaBatch drained;
        const bool extracted = dec.extract_batch(drained);
        const bool again_ok = dec.feed(datagram(9000, 1), tab, 1.0) && dec.last_reject() == Reject::none;
        std::string label = std::string(k.name) + ": cap accepted, one more refused, accepted again once drained";
        check(full_ok && over_rejected && dup_ok && extracted && again_ok, label.c_str());
    }

    // A refused datagram keeps what was decoded before the refusing record: the NPC row and the earlier section stay
    // applied (the sender's later deltas are built on that row), and only the refusing record is lost. The decoder is
    // drained first, so nothing but the refused datagram itself can mark it pending.
    for (int why = 0; why < 2; ++why)
    {
        StrTable tab;
        NpcBinDecoder dec;
        std::string fill = npcb_header(kPktHasExtra, 1);
        for (int q = 0; q < kCap; ++q)
            sec_bullet(fill, 1000 + q);
        fill.push_back(static_cast<char>(kSecEnd));
        const bool filled = dec.feed(fill, tab, 1.0);
        BinDeltaBatch filled_out;
        const bool filled_drained = dec.extract_batch(filled_out) && !dec.has_pending_render();

        NpcState npc;
        npc.uid = 77;
        npc.x = 123;
        npc.fl = kFlAlive;
        std::string d = npcb_header(kPktHasExtra, 2, 1);
        encode_npc_record_preinterned(npc, nullptr, true, 0, {}, 0, true, 5, 0, d);
        sec_cover(d, 77);
        if (why == 0)
        {
            for (int q = 0; q < kCap; ++q)
                sec_bullet(d, 9000 + q);
            sec_bullet(d, 20000);
        }
        else
            d.push_back(static_cast<char>(0x7f)); // an unknown section
        d.push_back(static_cast<char>(kSecEnd));
        const bool refused =
            !dec.feed(d, tab, 1.0) && dec.last_reject() == (why == 0 ? Reject::over_cap : Reject::malformed);
        const bool pending = dec.has_pending_render();
        const NpcState *row = dec.find(77);
        BinDeltaBatch drained;
        const bool extracted = dec.extract_batch(drained);
        check(filled && filled_drained && refused && pending && row && row->x == 123 && extracted &&
                  drained.dirty_rows.count(77) == 1 && drained.covers.size() == 1 &&
                  drained.bullets.size() == (why == 0 ? kMaxExtraVecCap : 0),
              why == 0 ? "a datagram refused over the cap keeps its NPC rows and earlier sections, marked pending"
                       : "a malformed datagram keeps its NPC rows and earlier sections, marked pending");
    }

    // Unresolved montages stay bounded: past the cap the oldest is dropped and counted, and the datagram (with the
    // sections after it) is still accepted.
    {
        StrTable tab;
        NpcBinDecoder dec;
        std::string d = npcb_header(kPktHasExtra, 1);
        for (int q = 0; q < kCap; ++q)
            sec_montage(d, 1000 + q, 98);
        d.push_back(static_cast<char>(kSecEnd));
        const bool full_ok = dec.feed(d, tab, 1.0) && dec.last_reject() == Reject::none;
        std::string more = npcb_header(kPktHasExtra, 2);
        sec_montage(more, 9000, 98);
        more.push_back(static_cast<char>(kSecEnd));
        const bool accepted = dec.feed(more, tab, 1.0) && dec.last_reject() == Reject::none;
        tab.feed_defs(str_defs_dg({{98, "late_text"}}));
        dec.resolve_pending(tab);
        BinDeltaBatch drained;
        const bool extracted = dec.extract_batch(drained);
        bool has_new = false, has_oldest = false;
        for (const auto &m : drained.montages)
        {
            has_new = has_new || m.uid == 9000;
            has_oldest = has_oldest || m.uid == 1000;
        }
        check(full_ok && accepted && extracted && drained.montages.size() == kMaxExtraVecCap && has_new &&
                  !has_oldest && dec.mon_dropped() == 1,
              "unresolved montages past the cap drop the oldest and keep the datagram");
    }

    // A string definition that resolves more records than the queue holds must not grow the queue: the surplus waits
    // in its pending map and joins the queue after the drain, with nothing lost.
    {
        struct Late
        {
            const char *name;
            void (*add)(std::string &, int32_t uid, uint16_t id);
            size_t (*count)(const BinDeltaBatch &);
        };
        const Late kinds_late[] = {
            {"look", [](std::string &d, int32_t uid, uint16_t id) { sec_look(d, uid, id); },
             [](const BinDeltaBatch &b) { return b.looks.size(); }},
            {"weapon", [](std::string &d, int32_t uid, uint16_t id) { sec_weapon(d, uid, id); },
             [](const BinDeltaBatch &b) { return b.weapons.size(); }},
            {"montage", [](std::string &d, int32_t uid, uint16_t id) { sec_montage(d, uid, id); },
             [](const BinDeltaBatch &b) { return b.montages.size(); }},
        };
        for (const Late &k : kinds_late)
        {
            StrTable tab;
            NpcBinDecoder dec;
            uint32_t seq = 1;
            bool fed = true;
            constexpr int kRounds = 2;
            const auto round_dg = [&](int round) {
                std::string d = npcb_header(kPktHasExtra, seq++);
                for (int q = 0; q < kCap; ++q)
                    k.add(d, 1000 + round * kCap + q, static_cast<uint16_t>(200 + round));
                d.push_back(static_cast<char>(kSecEnd));
                return d;
            };
            for (int round = 0; round < kRounds; ++round)
            {
                fed = fed && dec.feed(round_dg(round), tab, 1.0) && dec.last_reject() == Reject::none;
                tab.feed_defs(str_defs_dg({{static_cast<uint16_t>(200 + round), "late_text"}}));
                dec.resolve_pending(tab);
            }
            // The second round's records are resolvable but the queue is full, so they wait in the pending map. A
            // third round then never grows that map: looks and weapons refuse it; montages (transient) drop the
            // oldest waiting records for the newer ones and keep the datagram.
            const bool is_montage = std::string(k.name) == "montage";
            const bool third_fed = dec.feed(round_dg(kRounds), tab, 1.0);
            const bool third_ok = is_montage ? third_fed && dec.last_reject() == Reject::none &&
                                                   dec.mon_dropped() == static_cast<uint64_t>(kCap)
                                             : !third_fed && dec.last_reject() == Reject::over_cap;
            BinDeltaBatch first;
            const bool extracted = dec.extract_batch(first);
            const size_t first_n = k.count(first);
            size_t total = first_n;
            // Deferred records rejoin the queue on the next datagram, so a few drain rounds recover all of them.
            for (int round = 0; round < kRounds + 1; ++round)
            {
                std::string idle = npcb_header(0, seq++);
                fed = fed && dec.feed(idle, tab, 1.0);
                BinDeltaBatch next;
                if (dec.extract_batch(next))
                {
                    if (k.count(next) > kMaxExtraVecCap)
                        fed = false;
                    total += k.count(next);
                }
            }
            const std::string label =
                std::string(k.name) + ": a definition resolving more records than the cap keeps every queue bounded";
            // Montages: the third round (never defined) replaced the deferred second round in the pending map.
            const size_t want_total = static_cast<size_t>(is_montage ? kRounds - 1 : kRounds) * kMaxExtraVecCap;
            check(fed && third_ok && extracted && first_n == kMaxExtraVecCap && total == want_total, label.c_str());
        }
    }

    // A single section whose count alone exceeds the cap is refused before any record is read.
    for (int which = 0; which < 2; ++which)
    {
        StrTable tab;
        NpcBinDecoder dec;
        std::string ok512 = npcb_header(kPktHasExtra, 1);
        std::string over = npcb_header(kPktHasExtra, 2);
        for (std::string *d : {&ok512, &over})
        {
            const uint16_t cnt = d == &ok512 ? static_cast<uint16_t>(kCap) : static_cast<uint16_t>(kCap + 1);
            if (which == 0)
                sec_nu(*d, cnt, 70000);
            else
                sec_lost(*d, cnt, 70000);
            d->push_back(static_cast<char>(kSecEnd));
        }
        const bool a = dec.feed(ok512, tab, 1.0);
        BinDeltaBatch drained;
        dec.extract_batch(drained);
        const bool b = !dec.feed(over, tab, 1.0) && dec.last_reject() == Reject::over_cap;
        check(a && b, which == 0 ? "nu count of cap+1 is refused" : "lost count of cap+1 is refused");
    }

    // Truncation: cut at every byte. Only a cut on a section boundary may be accepted; everything else is refused.
    {
        std::string d = npcb_header(kPktHasExtra, 1);
        std::vector<size_t> boundary{d.size()};
        sec_montage(d, 7, 1);
        boundary.push_back(d.size());
        sec_weapon(d, 7, 1);
        boundary.push_back(d.size());
        sec_bullet(d, 7);
        boundary.push_back(d.size());
        sec_cover(d, 7);
        boundary.push_back(d.size());
        sec_look(d, 7, 1);
        boundary.push_back(d.size());
        sec_nu(d, 2, 7);
        boundary.push_back(d.size());
        sec_lost(d, 2, 7);
        boundary.push_back(d.size());
        sec_hit(d, 7);
        boundary.push_back(d.size());
        d.push_back(static_cast<char>(kSecEnd));
        boundary.push_back(d.size());
        bool all = true;
        for (size_t len = 0; len <= d.size(); ++len)
        {
            StrTable tab;
            tab.feed_defs(str_defs_dg({{1, "bw/fire_a"}}));
            NpcBinDecoder dec;
            const bool accepted = dec.feed(std::string_view(d).substr(0, len), tab, 1.0);
            const bool at_boundary = std::find(boundary.begin(), boundary.end(), len) != boundary.end();
            if (accepted != at_boundary)
                all = false;
        }
        check(all, "every truncation inside a section or the header is refused, every section boundary accepted");
    }
    {
        // Counts that promise far more than the datagram holds.
        StrTable tab;
        bool all = true;
        for (const std::string &d : {npcb_header(0, 1, 65535, 0), npcb_header(0, 2, 0, 65535),
                                     npcb_header(kPktIsPresence, 3) + std::string("\xff\xff", 2),
                                     npcb_header(kPktHasExtra, 4) + std::string("\x7f", 1)})
        {
            NpcBinDecoder dec;
            all = all && !dec.feed(d, tab, 1.0) && dec.last_reject() == Reject::malformed;
        }
        check(all, "oversized counts and an unknown section are refused as malformed");
    }

    // The snapshot text codec does not allocate for a count its bytes cannot back.
    {
        bool all = true;
        for (int k = 0; k < 8; ++k)
        {
            std::string d = "S2NS";
            BufW w(d);
            w.u8(1);
            w.i64(1000);
            w.u8(1);
            w.i64(0);
            w.i32(100);
            w.u32(0);
            for (int q = 0; q < k; ++q)
                w.u16(0);
            w.u16(65535);
            NpcSnapshot out;
            const bool rejected = !deserialize_snapshot(d, out);
            const size_t caps[8] = {out.npcs.capacity(),    out.montages.capacity(), out.weapons.capacity(),
                                    out.bullets.capacity(), out.covers.capacity(),   out.looks.capacity(),
                                    out.nu.capacity(),      out.lost_uids.capacity()};
            all = all && rejected && caps[k] == 0;
        }
        // The hit list follows the lost list; a count the remaining bytes cannot back is refused unsized.
        {
            std::string d = "S2NS";
            BufW w(d);
            w.u8(1);
            w.i64(1000);
            w.u8(1);
            w.i64(0);
            w.i32(100);
            w.u32(0);
            for (int q = 0; q < 8; ++q)
                w.u16(0);
            w.u16(static_cast<uint16_t>(kCap));
            NpcSnapshot out;
            all = all && !deserialize_snapshot(d, out) && out.hits.capacity() == 0;
        }
        check(all, "snapshot counts that exceed the remaining bytes are refused before any vector is sized");
    }
    return bad;
}

static int selftest()
{
    int bad = 0;
    auto check = [&](bool ok, const char *name) {
        std::printf("%s npcb %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok)
            ++bad;
    };
    bad += decoder_bounds_selftest();

    NpcSnapshot s;
    s.host_ms = 100000;
    s.has_radius = true;
    s.host_r = 12000.0;
    s.hp_scale = 10000;
    NpcState n;
    n.uid = 101;
    n.pid = 7;
    n.nm = "100101";
    n.x = 500;
    n.y = 1000;
    n.zg = 200;
    n.yaw_q = quantize_yaw(45.0);
    n.vx = 150;
    n.vy = -80;
    n.fl = kFlAlive | kFlAim;
    n.hp = 9500;
    n.sid = "Bandit_Novice_01";
    n.ext = true;
    s.npcs.push_back(n);

    const std::string text = serialize_snapshot(s);
    NpcSnapshot back;
    check(deserialize_snapshot(text, back) && back.npcs.size() == 1 && back.npcs[0].x == 500 &&
              back.npcs[0].sid == "Bandit_Novice_01",
          "snapshot text round trip");

    StrInterner interner;
    RecipientEncoder enc;
    StrTable tab;
    NpcBinDecoder dec;
    std::vector<std::string> p0, p1, p2;
    enc.encode(s, interner, 0, 0, 0, 1.0, p0, p1, p2);
    bool feedOk = true;
    for (const auto &d : p0)
    {
        uint8_t t = 0;
        if (!is_bin_pkt(d, t))
            continue;
        if (t == kTypeStr)
            feedOk = feedOk && tab.feed_defs(d);
        else
            feedOk = feedOk && dec.feed(d, tab, 1.0);
    }
    const NpcState *got = dec.find(101);
    check(feedOk && got && got->x == 500 && got->y == 1000 && got->hp == 9500 && got->sid == "Bandit_Novice_01",
          "encoder keyframe decodes");

    int64_t l = 0;
    check(nola::parse_i64("-42", l) && l == -42 && !nola::parse_i64("4x2", l), "nola::parse_i64 accepts and rejects");

    {
        const ScenarioResult sc = run_encoder_scenario();
        const WireDigest sp = run_str_peer_scenario();
        check(sc.total.npcs_key > 1000 && sc.total.npcs_delta > 1000 && sc.total.npcs_sleep_skip > 1000 &&
                  sc.total.npcs_settled_skip > 1000 && sc.total.wakes > 100 && sc.total.despawns > 10,
              "encoder scenario covers keyframes, deltas, sleep, settled corpses, wakes and despawns");
        check(sc.wire.h == 0xb3466065b8045711ULL && sc.wire.dgs == 1420 && sc.wire.bytes == 241316 &&
                  sc.stats == 0xd0aca3e1ae856710ULL,
              "encoder wire bytes and counters match the recorded digest");
        check(run_population_swing_digest() == 0x23ffa0e8f4482aa3ULL,
              "presence and despawn order is unchanged when the population swings in size");
        check(sp.h == 0x5d407cc6407461b1ULL && sp.dgs == 9 && sp.bytes == 300,
              "string definitions across the id range match the recorded digest");
    }

    Cursor c{std::string_view("\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10\x11\x12\x13\x14")};
    (void)build_snapshot(c, 0);

    std::mt19937 rng(0x4e5bu);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> len(0, 512);
    for (int i = 0; i < 1000; ++i)
    {
        std::string in;
        in.push_back(static_cast<char>(i % 256));
        const int n2 = len(rng);
        for (int k = 0; k < n2; ++k)
            in.push_back(static_cast<char>(byte(rng)));
        fuzz_one(reinterpret_cast<const uint8_t *>(in.data()), in.size());
    }
    std::printf("PASS npcb stress 1000 random inputs\n");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--selftest") == 0)
        return selftest();
    int n = 0;
    for (int i = 1; i < argc; ++i)
    {
        std::filesystem::path a(argv[i]);
        std::error_code ec;
        if (std::filesystem::is_directory(a, ec))
        {
            for (auto &e : std::filesystem::directory_iterator(a))
                if (e.is_regular_file())
                {
                    if (!replay_file(e.path()))
                    {
                        std::printf("FAIL cannot read %s\n", e.path().string().c_str());
                        return 1;
                    }
                    ++n;
                }
        }
        else if (!replay_file(a))
        {
            std::printf("FAIL cannot read %s\n", argv[i]);
            return 1;
        }
        else
            ++n;
    }
    if (n == 0)
    {
        std::printf("FAIL no inputs\n");
        return 1;
    }
    std::printf("PASS replayed %d inputs without a crash\n", n);
    return 0;
}
#endif
