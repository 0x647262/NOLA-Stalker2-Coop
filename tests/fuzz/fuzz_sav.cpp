// Fuzz target for the save-file codec: Names/parse/splice, puppet strip, and the wsplice wrapper.
// Replay mode (FUZZ_REPLAY) runs --selftest, a bounded random stress pass, and each corpus file.
#include "../../src/s2m_savefile.h"
#include "../../src/s2m_strip.h"
#include "../../src/s2m_wsplice.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>

namespace
{
constexpr size_t kMaxInput = 256u * 1024u;

template <class F> void guard(F &&f)
{
    try
    {
        f();
    }
    catch (const s2m_savefile::Unk &)
    {
    }
}

// Splits the payload at an offset chosen by its first byte, so one input drives two saves.
void split2(std::string_view in, std::string_view &a, std::string_view &b)
{
    const size_t at = in.empty() ? 0 : (static_cast<uint8_t>(in[0]) * (in.size() / 256 + 1)) % (in.size() + 1);
    a = in.substr(0, at);
    b = in.substr(at);
}

s2m_wsplice::Codec identity_codec(size_t *decodes = nullptr)
{
    s2m_wsplice::Codec c;
    c.dec = [decodes](const std::string &stream, uint32_t, std::string &raw, std::string &) {
        if (decodes)
            ++*decodes;
        raw = stream;
        return true;
    };
    c.enc = [](const std::string &raw, std::string &stream, std::string &) {
        stream = raw;
        return true;
    };
    return c;
}

// Little-endian field writer for the synthetic save layouts below.
void put_le(std::string &s, uint32_t v, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i)
        s += static_cast<char>((v >> (8 * i)) & 0xffu);
}

void put_name(std::string &s, std::string_view n)
{
    put_le(s, static_cast<uint32_t>(n.size()), 2);
    s += n;
}

// Synthetic save raw that passes the header check: version, name-table offset (9 bytes in), one item section
// whose single item body is `body`, then a name table of two groups. Fuzz bytes land in the item parser.
std::string framed_save(std::string_view body)
{
    constexpr std::string_view kItemKey = "struct FModelItem";
    std::string item;
    put_le(item, static_cast<uint32_t>(kItemKey.size()), 2);
    item += kItemKey;
    put_le(item, 1, 4); // item count
    item += '\x01';     // item 0 is present
    item += body;

    std::string raw;
    put_le(raw, s2m_savefile::kVersion, 4);
    raw += '\0';
    put_le(raw, static_cast<uint32_t>(9 + item.size()), 4); // name table starts right after the item section
    raw += item;
    put_le(raw, 1, 2); // group 0: one table
    put_le(raw, 2, 2); //   with two names
    put_name(raw, "item_a");
    put_name(raw, "item_b");
    put_le(raw, 1, 2); // group 1: one table
    put_le(raw, 1, 2); //   with one name
    put_name(raw, "Player");
    return raw;
}

void op_names(std::string_view in)
{
    s2m_savefile::Names n;
    n.parse(std::string(in));
}

void splice_pair(const std::string &host, const std::string &donor)
{
    const auto hP = s2m_savefile::parse(host, true);
    const auto dP = s2m_savefile::parse(donor, false);
    (void)s2m_savefile::character(host, hP);
    s2m_savefile::Opt opt;
    s2m_savefile::Report rep;
    (void)s2m_savefile::splice(host, hP, donor, dP, opt, rep);
}

void op_parse_splice(std::string_view in)
{
    std::string_view a, b;
    split2(in, a, b);
    splice_pair(std::string(a), std::string(b));
}

// Both saves get the synthetic header, so the splice runs on framed item bodies.
void op_framed_splice(std::string_view in)
{
    std::string_view a, b;
    split2(in, a, b);
    splice_pair(framed_save(a), framed_save(b));
}

void op_strip(std::string_view in, bool copyClean)
{
    s2m_strip::Report rep;
    std::string err;
    (void)s2m_strip::strip(std::string(in), rep, err, copyClean);
    (void)rep.summary();
}

void op_framed_strip(std::string_view in, bool copyClean)
{
    op_strip(framed_save(in), copyClean);
}

void op_decode_file(std::string_view in)
{
    std::string rawOut, err;
    (void)s2m_wsplice::decode(std::string(in), identity_codec(), rawOut, err);
}

void op_wrap_run(std::string_view in, bool fresh)
{
    if (in.size() < 4)
        return;
    std::string_view a, b;
    split2(in.substr(4), a, b);
    const auto rs = static_cast<uint32_t>(static_cast<uint8_t>(in[0])) |
                    (static_cast<uint32_t>(static_cast<uint8_t>(in[1])) << 8) |
                    (static_cast<uint32_t>(static_cast<uint8_t>(in[2])) << 16) |
                    (static_cast<uint32_t>(static_cast<uint8_t>(in[3])) << 24);
    const std::string stream(b);
    const std::string world = s2m_savefile::file_wrap(stream, rs);
    s2m_savefile::Opt opt;
    s2m_wsplice::Out out;
    std::string raw, err;
    (void)s2m_wsplice::run_raw(std::string(a), world, identity_codec(), opt, fresh, out, raw, err);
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
        guard([&] { op_names(in); });
        break;
    case 1:
        guard([&] { op_parse_splice(in); });
        break;
    case 2:
        guard([&] { op_strip(in, (mode & 0x40) != 0); });
        break;
    case 3:
        guard([&] { op_decode_file(in); });
        break;
    case 4:
        guard([&] { op_wrap_run(in, (mode & 0x40) != 0); });
        break;
    case 6:
        guard([&] { op_framed_splice(in); });
        break;
    case 7:
        guard([&] { op_framed_strip(in, (mode & 0x40) != 0); });
        break;
    default:
        guard([&] { op_parse_splice(in); });
        guard([&] { op_strip(in, true); });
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
        std::printf("%s sav %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok)
            ++bad;
    };

    // Minimal raw save: version word 0xBB followed by zero padding.
    std::string raw(64, '\0');
    raw[0] = static_cast<char>(0xBB);

    const std::string file = s2m_savefile::file_wrap(raw, 64);
    uint32_t rs = 0;
    std::string stream, err;
    check(s2m_savefile::file_split(file, rs, stream, err) && rs == 64 && stream == raw, "wrap/split round trip");

    std::string torn = file;
    torn[10] = static_cast<char>(torn[10] ^ 1);
    check(!s2m_savefile::file_split(torn, rs, stream, err), "crc mismatch rejected");

    std::string out;
    check(s2m_wsplice::decode(file, identity_codec(), out, err) && out == raw, "decode known version");

    std::string badVer = raw;
    badVer[0] = 0x01;
    check(!s2m_wsplice::decode(s2m_savefile::file_wrap(badVer, 64), identity_codec(), out, err),
          "decode rejects unknown version");

    size_t decodes = 0;
    check(
        !s2m_wsplice::decode(s2m_savefile::file_wrap("x", 512u * 1024u * 1024u), identity_codec(&decodes), out, err) &&
            decodes == 0,
        "oversized raw header refused before decoder");

    bool threw = false;
    try
    {
        s2m_savefile::Names n;
        n.parse(raw.substr(0, 8));
    }
    catch (const s2m_savefile::Unk &)
    {
        threw = true;
    }
    check(threw, "short raw throws Unk");

    // The framed header passes the name-table check, so framed inputs reach the item section.
    bool framedOk = true;
    try
    {
        s2m_savefile::Names framedNames;
        framedNames.parse(framed_save(""));
    }
    catch (const s2m_savefile::Unk &)
    {
        framedOk = false;
    }
    check(framedOk, "framed header passes name table");

    std::mt19937 rng(0x5a17u);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> len(0, 512);
    for (int i = 0; i < 1000; ++i)
    {
        std::string buf(static_cast<size_t>(len(rng)), '\0');
        for (char &c : buf)
            c = static_cast<char>(byte(rng));
        std::string in;
        in.push_back(static_cast<char>(i % 256));
        in += buf;
        fuzz_one(reinterpret_cast<const uint8_t *>(in.data()), in.size());
    }
    std::printf("PASS sav stress 1000 random inputs\n");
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
