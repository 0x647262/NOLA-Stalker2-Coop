// Fuzz target for the vault TLV container, envelope/player codecs, fastcdc delta codec, and wpkg parser.
// Round-trip invariants on encoder output abort the process, so libFuzzer and replay both report them.
// Replay mode (FUZZ_REPLAY) runs --selftest, a bounded random stress pass, and each corpus file.
#include "../../src/nola_fastcdc.h"
#include "../../src/nola_tlv.h"
#include "../../src/s2m_vault_meta.h"
#include "../../src/s2m_wpkg.h"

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
#include <utility>
#include <vector>

namespace meta = s2m_vault::meta;

namespace
{
constexpr size_t kMaxInput = 128u * 1024u;

[[noreturn]] void invariant(const char *what)
{
    std::fprintf(stderr, "invariant violated: %s\n", what);
    std::abort();
}

void split2(std::string_view in, std::string_view &a, std::string_view &b)
{
    const size_t at = in.empty() ? 0 : (static_cast<uint8_t>(in[0]) * (in.size() / 256 + 1)) % (in.size() + 1);
    a = in.substr(0, at);
    b = in.substr(at);
}

std::span<const uint8_t> as_bytes(std::string_view s)
{
    return {reinterpret_cast<const uint8_t *>(s.data()), s.size()};
}

std::vector<uint8_t> to_bytes(std::string_view s)
{
    const auto bytes = as_bytes(s);
    return std::vector<uint8_t>(bytes.begin(), bytes.end());
}

// Walks every record and recurses into payloads up to a fixed depth, touching each typed accessor.
void walk(std::span<const uint8_t> buf, int depth)
{
    nola::tlv::Reader r(buf);
    uint16_t tag = 0;
    std::span<const uint8_t> p;
    while (r.next(tag, p))
    {
        uint8_t u8 = 0;
        uint16_t u16 = 0;
        uint32_t u32 = 0;
        uint64_t u64 = 0;
        int32_t i32 = 0;
        int64_t i64 = 0;
        float f32 = 0;
        double f64 = 0;
        (void)nola::tlv::Reader::as_str(p);
        (void)nola::tlv::Reader::as_u8(p, u8);
        (void)nola::tlv::Reader::as_u16(p, u16);
        (void)nola::tlv::Reader::as_u32(p, u32);
        (void)nola::tlv::Reader::as_u64(p, u64);
        (void)nola::tlv::Reader::as_i32(p, i32);
        (void)nola::tlv::Reader::as_i64(p, i64);
        (void)nola::tlv::Reader::as_f32(p, f32);
        (void)nola::tlv::Reader::as_f64(p, f64);
        if (depth < 3)
            walk(p, depth + 1);
    }
    (void)r.corrupt();
    (void)r.eof();
}

// Records built from the input must come back byte-identical through Writer and Reader.
void op_tlv_roundtrip(std::string_view in)
{
    nola::tlv::Writer w;
    std::vector<std::pair<uint16_t, std::string>> recs;
    size_t pos = 0;
    while (pos + 3 <= in.size() && recs.size() < 64)
    {
        const auto tag = static_cast<uint16_t>(static_cast<uint8_t>(in[pos]) |
                                               (static_cast<uint16_t>(static_cast<uint8_t>(in[pos + 1])) << 8));
        const size_t n = std::min<size_t>(static_cast<uint8_t>(in[pos + 2]), in.size() - pos - 3);
        const std::string_view v = in.substr(pos + 3, n);
        if (!w.write_str(tag, v))
            invariant("tlv write_str rejected bounded payload");
        recs.emplace_back(tag, std::string(v));
        pos += 3 + n;
    }
    const std::vector<uint8_t> bytes = w.take();
    nola::tlv::Reader r{std::span<const uint8_t>(bytes)};
    for (const auto &[tag, v] : recs)
    {
        uint16_t t = 0;
        std::span<const uint8_t> p;
        if (!r.next(t, p) || t != tag || nola::tlv::Reader::as_str(p) != v)
            invariant("tlv record mismatch");
    }
    uint16_t t = 0;
    std::span<const uint8_t> p;
    if (r.next(t, p) || r.corrupt())
        invariant("tlv trailing data or corruption after writer output");
}

void op_frame(std::string_view in)
{
    const auto frame = nola::tlv::pack_frame(as_bytes(in), 0);
    std::span<const uint8_t> body;
    uint16_t flags = 0xFFFF;
    std::string err;
    if (!nola::tlv::unpack_frame(std::span<const uint8_t>(frame), body, &flags, &err))
        invariant("pack_frame output rejected by unpack_frame");
    if (flags != 0 || body.size() != in.size() || std::memcmp(body.data(), in.data(), in.size()) != 0)
        invariant("frame body mismatch");

    std::span<const uint8_t> raw_body;
    (void)nola::tlv::unpack_frame(as_bytes(in), raw_body, nullptr, nullptr);
}

void op_player(std::string_view in)
{
    meta::EnvPlayer p;
    if (!meta::decode_player_blob(as_bytes(in), p))
        return;
    const auto blob = meta::encode_player_blob(p);
    meta::EnvPlayer q;
    if (!meta::decode_player_blob(std::span<const uint8_t>(blob), q))
        invariant("encoded player blob rejected");
}

void op_envelope(std::string_view in)
{
    meta::EnvEnvelope env;
    std::string err;
    if (!meta::decode_envelope(as_bytes(in), env, &err))
        return;
    const auto frame = meta::encode_envelope(env);
    meta::EnvEnvelope again;
    if (!meta::decode_envelope(std::span<const uint8_t>(frame), again, nullptr))
        invariant("encoded envelope rejected");
}

// Structured envelope: every field is sliced from the input, so the frame is valid by construction.
// Corrupting one checksummed body byte must make decode fail.
void op_envelope_build(std::string_view in)
{
    const size_t third = in.size() / 3;
    meta::EnvEnvelope env;
    env.header.hguid = "0123456789abcdef0123456789abcdef";
    env.header.cid = "cid:" + std::string(in.substr(0, third));
    env.header.kh = static_cast<int32_t>(third);
    env.header.unix_ms = in.size();
    env.header.pak_sig = "pak:" + std::string(in.substr(third, third));
    env.world.loot_taken = std::string(in.substr(2 * third));
    env.world.dobj_broken.emplace_back(in.substr(0, third));
    meta::EnvPlayer p;
    p.ckey = "plr";
    p.first_kh = 0;
    p.latest_kh = static_cast<int32_t>(third);
    p.money = static_cast<int64_t>(in.size());
    p.seq = in.size();
    p.taken_mine = std::string(in.substr(third));
    env.players.emplace("plr", p);

    const auto frame = meta::encode_envelope(env);
    meta::EnvEnvelope back;
    if (!meta::decode_envelope(std::span<const uint8_t>(frame), back, nullptr))
        invariant("structured envelope rejected");
    const auto it = back.players.find("plr");
    if (back.header.cid != env.header.cid || back.header.kh != env.header.kh ||
        back.world.loot_taken != env.world.loot_taken || it == back.players.end() ||
        it->second.taken_mine != p.taken_mine)
        invariant("envelope round-trip mismatch");

    std::span<const uint8_t> body;
    if (!nola::tlv::unpack_frame(std::span<const uint8_t>(frame), body, nullptr, nullptr))
        invariant("encoded envelope frame rejected by unpack_frame");
    auto bad = frame;
    bad[static_cast<size_t>(body.data() - frame.data()) + in.size() % body.size()] ^= 0x5A;
    meta::EnvEnvelope mangled;
    if (meta::decode_envelope(std::span<const uint8_t>(bad), mangled, nullptr))
        invariant("corrupted envelope body accepted");
}

nola::cdc::Codec identity_cdc()
{
    nola::cdc::Codec c;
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

void op_cdc(std::string_view in)
{
    std::string_view a, b;
    split2(in, a, b);
    const nola::cdc::Codec codec = identity_cdc();
    const nola::cdc::WorldIndex base = nola::cdc::build_index("base", to_bytes(a));

    std::vector<uint8_t> outRaw;
    std::string err, want;
    (void)nola::cdc::decode_delta(as_bytes(in), std::span<const uint8_t>(base.raw), base.contentId, &codec, outRaw,
                                  &err, &want);

    const nola::cdc::WorldIndex target = nola::cdc::build_index("target", to_bytes(b));
    std::vector<uint8_t> frame;
    if (!nola::cdc::encode_delta(target, &base, &codec, frame, nullptr, &err))
        return;
    std::vector<uint8_t> back;
    if (!nola::cdc::decode_delta(std::span<const uint8_t>(frame), std::span<const uint8_t>(base.raw), base.contentId,
                                 &codec, back, &err, nullptr))
        invariant("encode_delta output rejected by decode_delta");
    if (back != target.raw)
        invariant("delta round trip mismatch");
}

void op_wpkg(std::string_view in)
{
    s2m_wpkg::Pkg pkg;
    std::string err;
    (void)s2m_wpkg::parse(std::string(in), pkg, err);
}

int fuzz_one(const uint8_t *data, size_t size)
{
    if (size == 0 || size > kMaxInput)
        return 0;
    const uint8_t mode = data[0];
    const std::string_view in(reinterpret_cast<const char *>(data + 1), size - 1);
    switch (mode % 8)
    {
    case 0:
        walk(as_bytes(in), 0);
        break;
    case 1:
        op_tlv_roundtrip(in);
        break;
    case 2:
        op_frame(in);
        break;
    case 3:
        op_player(in);
        break;
    case 4:
        op_envelope(in);
        break;
    case 5:
        op_cdc(in);
        break;
    case 6:
        op_envelope_build(in);
        break;
    default:
        op_wpkg(in);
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
        std::printf("%s vault_tlv %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok)
            ++bad;
    };

    meta::EnvEnvelope env;
    env.header.hguid = "guid-1";
    env.header.cid = "cid-1";
    env.world.shared_stash = "stash";
    meta::EnvPlayer pl;
    pl.ckey = "ck-1";
    pl.x = 1.5;
    pl.y = -2.25;
    env.players["ck-1"] = pl;

    const auto frame = meta::encode_envelope(env);
    meta::EnvEnvelope back;
    std::string err;
    check(meta::decode_envelope(std::span<const uint8_t>(frame), back, &err) && back.header.hguid == "guid-1" &&
              back.players.count("ck-1") == 1 && back.players["ck-1"].ckey == "ck-1",
          "envelope round trip");

    auto torn = frame;
    torn[torn.size() / 2] ^= 0x5A;
    meta::EnvEnvelope tornOut;
    check(!meta::decode_envelope(std::span<const uint8_t>(torn), tornOut, nullptr), "torn envelope rejected");

    const std::vector<uint8_t> body = {1, 2, 3, 4, 5};
    const auto fr = nola::tlv::pack_frame(std::span<const uint8_t>(body), 0);
    std::span<const uint8_t> outBody;
    check(nola::tlv::unpack_frame(std::span<const uint8_t>(fr), outBody, nullptr, nullptr) &&
              outBody.size() == body.size(),
          "frame round trip");

    nola::cdc::Codec codec = identity_cdc();
    std::vector<uint8_t> baseRaw(64u * 1024u);
    for (size_t i = 0; i < baseRaw.size(); ++i)
        baseRaw[i] = static_cast<uint8_t>((i * 131u) ^ (i >> 7));
    std::vector<uint8_t> targetRaw = baseRaw;
    targetRaw[1000] ^= 0x33;
    const nola::cdc::WorldIndex base = nola::cdc::build_index("base", baseRaw);
    const nola::cdc::WorldIndex target = nola::cdc::build_index("target", targetRaw);
    std::vector<uint8_t> deltaFrame;
    bool enc = nola::cdc::encode_delta(target, &base, &codec, deltaFrame, nullptr, &err);
    std::vector<uint8_t> deltaOut;
    check(enc &&
              nola::cdc::decode_delta(std::span<const uint8_t>(deltaFrame), std::span<const uint8_t>(base.raw),
                                      base.contentId, &codec, deltaOut, &err, nullptr) &&
              deltaOut == targetRaw,
          "delta encode/decode round trip");
    s2m_wpkg::Pkg pkg;
    check(!s2m_wpkg::parse(std::string("not a package"), pkg, err), "non-package text rejected");

    std::mt19937 rng(0x7e1au);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> len(0, 512);
    for (int i = 0; i < 1000; ++i)
    {
        std::string in;
        in.push_back(static_cast<char>(i % 256));
        const int n = len(rng);
        for (int k = 0; k < n; ++k)
            in.push_back(static_cast<char>(byte(rng)));
        fuzz_one(reinterpret_cast<const uint8_t *>(in.data()), in.size());
    }
    std::printf("PASS vault_tlv stress 1000 random inputs\n");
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
