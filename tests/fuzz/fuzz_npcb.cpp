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

static int selftest()
{
    int bad = 0;
    auto check = [&](bool ok, const char *name) {
        std::printf("%s npcb %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok)
            ++bad;
    };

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
