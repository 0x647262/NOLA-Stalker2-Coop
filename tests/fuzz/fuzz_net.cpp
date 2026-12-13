#include "../../src/s2r_net_internal.h"
#include "s2x_int.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>

namespace fz
{
using namespace s2r;

struct Env
{
    Config cfg;
    std::wstring dir;
    Env()
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        dir = std::wstring(tmp) + L"nola_fuzz_" + std::to_wstring(GetCurrentProcessId());
        cfg.role = "host";
        cfg.maxclients = proto::MAXV;
        cfg.dir = dir + L"\\hub";
        cfg.slot_silent = 2;
        cfg.slot_left = 6;
        cfg.peer_gap = 0;
        cfg.relay_tags = {"@W", "H", "D", "L", "K", "J", "RS", "AS", "AK"};
        x0::in::load_default_tables(x0::in::flags(), nullptr);
        x0::in::flags().set("netrel", x0::Val::I(1), nullptr, "fuzz");
        base = x0::in::flags();
    }
    x0::in::Flags base;
    void reset()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir + L"\\hub", ec);
        std::filesystem::create_directories(dir + L"\\cl", ec);
        std::FILE *f = nullptr;
        _wfopen_s(&f, (dir + L"\\cl\\sx_want.txt").c_str(), L"wb");
        if (f)
        {
            std::fputs("123\n", f);
            std::fclose(f);
        }
        x0::in::flags() = base;
    }
};

static Env &env()
{
    static Env e;
    return e;
}

static sockaddr_in addr_of(int i)
{
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)(40000 + i));
    a.sin_addr.s_addr = htonl(0x7F000001u + (uint32_t)i);
    return a;
}

static void bridge_in(x0::in::Bridge &b, int v, const std::string &text, double now)
{
    bool ch = false;
    b.take_in_view(v, text, now, ch);
    if (b.logs.size() > 64)
        b.logs.clear();
}

static void run(const uint8_t *data, size_t size)
{
    Env &e = env();
    e.reset();
    Hub hub(e.cfg);
    uint64_t sent = 0;
    hub.send = [&](const std::string &dg, const sockaddr_in &) {
        sent += dg.size();
        return true;
    };
    hub.say = [](const std::string &) {};
    hub.warn = [](const char *, const std::string &) {};
    hub.view_bye = [](int, const std::string &, bool) {};
    hub.publish = [](const Roster &) {};
    Roster ros;
    CRx crx;
    crx.say = [](const std::string &) {};
    crx.warn = [](const char *, const std::string &) {};
    crx.view_bye = [](int, const std::string &, bool) {};
    crx.publish = [&](const Roster &r) { ros = r; };
    crx.roster = [&] { return ros; };
    x0::in::Bridge br;
    crx.put_view = [&](int v, std::string t, double now) { bridge_in(br, v, t, now); };
    proto::Assembler asmb;
    proto::SaveXfer sx(e.dir + L"\\cl", [](const std::string &) {});
    auto sxs = [&](const std::string &dg) { sent += dg.size(); };
    Stats st;
    uint64_t tot = 0;
    double now = 100.0;
    std::set<std::string> need = {"a1", "b2"};
    try
    {
        sx.tick(now, sxs);
    }
    catch (const std::exception &)
    {
    }
    size_t p = 0;
    int n = 0;
    while (p < size && n < 256)
    {
        uint8_t ctl = data[p++];
        size_t len = 0;
        if (p + 2 <= size)
        {
            len = (size_t)data[p] | ((size_t)data[p + 1] << 8);
            p += 2;
        }
        else
            p = size;
        if (len > size - p)
            len = size - p;
        std::string_view dg(reinterpret_cast<const char *>(data + p), len);
        p += len;
        ++n;
        now += 0.02 + 0.25 * (ctl >> 4);
        int route = ctl & 3, who = (ctl >> 2) & 3;
        if (route == 0)
        {
            hub.rx(dg, addr_of(who), now, st, tot);
            hub.tick(now);
            hub.render(need, now, 0, [&](int v, std::string t) { bridge_in(br, v, t, now); });
        }
        else if (route == 1)
        {
            bool s2 = dg.size() >= 4 && dg[0] == 'S' && dg[1] == '2' && (uint8_t)dg[2] == proto::PROTO;
            uint8_t typ = s2 ? (uint8_t)dg[3] : 0;
            if (s2 && (typ == proto::T_PEER || typ == proto::T_ROSTER || typ == proto::T_FULL))
                crx.rx(dg, typ, now, st);
            else
            {
                std::string msg;
                asmb.feed(dg, now, msg);
                std::string out;
                if (asmb.render(need, now, (ctl & 0x40) ? 1.5 : 0, out, -1))
                    bridge_in(br, 0, out, now);
            }
        }
        else if (route == 2)
        {
            bool s2 = dg.size() >= 4 && dg[0] == 'S' && dg[1] == '2' && (uint8_t)dg[2] == proto::PROTO;
            if (s2 &&
                ((uint8_t)dg[3] == proto::T_SXW || (uint8_t)dg[3] == proto::T_SXI || (uint8_t)dg[3] == proto::T_SXC))
            {
                try
                {
                    sx.feed(dg, sxs);
                    sx.tick(now, sxs);
                }
                catch (const std::exception &)
                {
                }
            }
            else
                bridge_in(br, who, std::string(dg), now);
        }
        else
        {
            int64_t nonce = 0;
            disc::is_probe(dg, nonce);
            disc::Host h;
            if (disc::parse_reply(dg, h, nonce))
            {
                std::vector<disc::Host> v;
                disc::add_host(v, h);
                disc::pick(v, {h.id});
            }
            std::string ip;
            int port = 0;
            disc::parse_addr(dg, ip, port);
            x1_relay(dg, e.cfg.relay_tags);
        }
    }
}
} // namespace fz

static std::optional<std::string> envString(const char *name)
{
    char *value = nullptr;
    size_t len = 0;
    if (_dupenv_s(&value, &len, name) != 0 || !value)
        return std::nullopt;
    std::string out(value);
    std::free(value);
    return out;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const std::optional<std::string> cur = envString("NOLA_FUZZ_CUR");
    if (cur)
    {
        std::string p = *cur + "\\cur_" + std::to_string(GetCurrentProcessId()) + ".bin";
        std::FILE *f = nullptr;
        fopen_s(&f, p.c_str(), "wb");
        if (f)
        {
            std::fwrite(data, 1, size, f);
            std::fclose(f);
        }
    }
    fz::run(data, size);
    return 0;
}

#ifdef FUZZ_REPLAY
static bool replay_file(const std::filesystem::path &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    fz::run(reinterpret_cast<const uint8_t *>(b.data()), b.size());
    return true;
}

static int crx_selftest()
{
    using namespace s2r;
    using js::V;
    int bad = 0;
    int put_n = 0, put_v = -1, bye_n = 0;
    Roster cur;
    CRx c;
    c.say = [](const std::string &) {};
    c.warn = [](const char *, const std::string &) {};
    c.view_bye = [&](int, const std::string &, bool) { ++bye_n; };
    c.publish = [&](const Roster &r) { cur = r; };
    c.roster = [&] { return cur; };
    c.put_view = [&](int v, std::string, double) {
        ++put_n;
        put_v = v;
    };
    Stats st;

    V ro = V::Object();
    ro.set("you", V::Int(1));
    ro.set("max", V::Int(3));
    ro.set("w", V::Str("w1"));
    V ps = V::Arr();
    for (int i = 1; i <= 3; ++i)
    {
        V e = V::Object();
        e.set("pid", V::Int(i));
        e.set("sid", V::Str("s" + std::to_string(i)));
        e.set("st", V::Str("up"));
        ps.a.push_back(std::move(e));
    }
    ro.set("peers", std::move(ps));
    c.rx(proto::pack(proto::T_ROSTER, ro), proto::T_ROSTER, 100.0, st);
    bool roster_ok = c.you == 1 && c.max == 3;
    if (!roster_ok)
    {
        std::printf("FAIL crx: roster you=%d max=%d\n", c.you, c.max);
        ++bad;
    }

    V pe = V::Object();
    pe.set("pid", V::Int(2));
    pe.set("sid", V::Str("s2"));
    pe.set("f", V::Int(1));
    c.rx(proto::pack(proto::T_PEER, pe), proto::T_PEER, 100.1, st);
    bool peer_ok = put_n == 1 && put_v == 1;
    if (!peer_ok)
    {
        std::printf("FAIL crx: peer put_n=%d put_v=%d\n", put_n, put_v);
        ++bad;
    }

    ro.set("you", V::Int(2));
    c.rx(proto::pack(proto::T_ROSTER, ro), proto::T_ROSTER, 100.2, st);
    bool slot_ok = bye_n >= 1 && c.you == 2;
    if (!slot_ok)
    {
        std::printf("FAIL crx: slot bye_n=%d you=%d\n", bye_n, c.you);
        ++bad;
    }

    if (!bad)
        std::printf("PASS crx roster/peer/slot\n");
    return bad;
}

// Pieces for strings that mix plain ASCII runs, escapes, controls, multi-byte sequences and malformed bytes.
static std::string mixed_string(uint32_t &rng)
{
    static const char *const kPieces[] = {"plain ascii run",
                                          "x",
                                          "quote\"inside",
                                          "back\\slash",
                                          "\n",
                                          "\r",
                                          "\t",
                                          "\b",
                                          "\f",
                                          "\x01",
                                          "\x1f",
                                          "\x7f",
                                          "caf\xc3\xa9",
                                          "\xe6\x97\xa5\xe6\x9c\xac",
                                          "\xf0\x9f\x98\x80",
                                          "\xf0\x9f\x8e\xae",
                                          "\x80",
                                          "\xbf",
                                          "\xc3",
                                          "\xe6\x97",
                                          "\xff",
                                          "\xf0\x9f",
                                          "0123456789abcdefghijklmnopqrstuvwxyz",
                                          "~!#$%&'()*+,-./:;<=>?@[]^_`{|}"};
    auto next = [&] {
        rng = rng * 1664525u + 1013904223u;
        return rng >> 8;
    };
    std::string out;
    const uint32_t n = next() % 12;
    for (uint32_t i = 0; i < n; ++i)
        out += kPieces[next() % (sizeof kPieces / sizeof kPieces[0])];
    return out;
}

static std::string nested(size_t levels, bool object, const char *leaf)
{
    std::string t;
    for (size_t i = 0; i < levels; ++i)
        t += object ? "{\"k\":" : "[";
    t += leaf;
    for (size_t i = 0; i < levels; ++i)
        t += object ? "}" : "]";
    return t;
}

static int json_selftest()
{
    using namespace s2r;
    using js::V;
    int bad = 0;
    auto check = [&](bool ok, const char *what) {
        std::printf("%s json %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++bad;
    };

    // Nesting: 64 containers on one path parse, the 65th is refused, whatever sits at the bottom.
    for (const char *leaf : {"1", "null", "\"s\"", "[]", "{}"})
        for (bool object : {false, true})
        {
            const size_t leaf_levels = (leaf[0] == '[' || leaf[0] == '{') ? 1 : 0;
            V v;
            std::string err;
            const bool ok64 = js::parse(nested(64 - leaf_levels, object, leaf), v, &err);
            V w;
            std::string err65;
            const bool ok65 = js::parse(nested(65 - leaf_levels, object, leaf), w, &err65);
            const std::string what = std::string("64 nested ") + (object ? "objects" : "arrays") + " over " + leaf +
                                     " parse and 65 are refused";
            check(ok64 && !ok65 && err65.find("recursion") != std::string::npos, what.c_str());
        }
    {
        V v;
        std::string err;
        check(!js::parse(nested(100000, false, "1"), v, &err), "extreme nesting is refused without recursing");
    }
    {
        V v;
        check(js::parse(R"({"a":[{"b":[1,2,{"c":[]}]}],"d":{"e":{"f":"g"}}})", v), "ordinary wire shapes still parse");
    }

    // dump of strings: exact text for representative inputs, then a digest over a mixed corpus.
    auto dumps_str = [](const std::string &s) { return js::dumps(V::Str(s), true); };
    check(dumps_str("plain") == "\"plain\"", "ascii passes through");
    check(dumps_str("a\"b\\c") == "\"a\\\"b\\\\c\"", "quote and backslash are escaped");
    check(dumps_str("\n\r\t\b\f") == "\"\\n\\r\\t\\b\\f\"", "short escapes");
    check(dumps_str("\x01\x1f\x7f") == "\"\\u0001\\u001f\\u007f\"", "control bytes use \\u escapes");
    check(dumps_str("caf\xc3\xa9") == "\"caf\\u00e9\"", "two-byte sequence");
    check(dumps_str("\xe6\x97\xa5") == "\"\\u65e5\"", "three-byte sequence");
    check(dumps_str("\xf0\x9f\x98\x80") == "\"\\ud83d\\ude00\"", "four-byte sequence becomes a surrogate pair");
    check(dumps_str("\xe6\x97") == "\"\\u0197\"", "a sequence cut short decodes the bytes that exist");
    check(dumps_str("") == "\"\"", "empty string");
    {
        uint64_t h = 14695981039346656037ULL, n = 0;
        uint32_t rng = 0x9e3779b9u;
        for (int i = 0; i < 4000; ++i)
        {
            V o = V::Object();
            o.set(mixed_string(rng), V::Str(mixed_string(rng)));
            const std::string d = js::dumps(o, true);
            for (unsigned char c : d)
            {
                h ^= c;
                h *= 1099511628211ULL;
            }
            n += d.size();
        }
        check(h == 0x704613ecbe781e90ULL && n == 418354, "dump output over a mixed corpus matches the recorded digest");
    }
    return bad;
}

// The assembler's warning for a refused T_NPCB names why it was refused.
static int npcb_reject_selftest()
{
    using namespace s2r;
    int bad = 0;
    auto header = [] {
        std::string d = "S2";
        d.push_back(static_cast<char>(bin::kProtoVer));
        d.push_back(static_cast<char>(bin::kTypeNpcB));
        bin::BufW w(d);
        w.u8(bin::kBinVer);
        w.u8(bin::kPktHasExtra);
        w.u16(1);
        w.u32(1);
        w.i64(5000);
        w.u16(0);
        w.u16(0);
        return d;
    };
    std::string over = header();
    over.push_back(static_cast<char>(bin::kSecNu));
    over.push_back(static_cast<char>((bin::kMaxExtraVecCap + 1) & 0xFF));
    over.push_back(static_cast<char>((bin::kMaxExtraVecCap + 1) >> 8));
    std::string malformed = header();
    malformed.push_back('\x7f');
    for (const auto &[dg, want] : {std::pair<const std::string &, const char *>{over, "reason=over_cap"},
                                   std::pair<const std::string &, const char *>{malformed, "reason=malformed"}})
    {
        proto::Assembler asmb;
        std::string msg;
        const auto e = asmb.feed(dg, 1.0, msg);
        const bool ok = e == proto::Assembler::Err::corrupt && msg.find(want) != std::string::npos;
        std::printf("%s npcb refusal warning names %s\n", ok ? "PASS" : "FAIL", want);
        if (!ok)
            ++bad;
    }
    return bad;
}

static int selftest()
{
    int crx_bad = crx_selftest() + json_selftest() + npcb_reject_selftest();
    using namespace s2r;
    using js::V;
    struct Case
    {
        int64_t size, ch;
        bool ok;
    };
    const Case cases[] = {{3000, 1100, true},
                          {1ll << 40, 1100, false},
                          {1000, 1 << 20, false},
                          {proto::SX_MAX_SIZE, 1, false},
                          {64ll << 20, 1100, true}};
    int bad = crx_bad;
    for (auto &c : cases)
    {
        fz::Env &e = fz::env();
        e.reset();
        std::wstring part = e.dir + L"\\cl\\sx_in.part";
        bool threw = false;
        {
            proto::SaveXfer sx(e.dir + L"\\cl", [](const std::string &) {});
            auto snd = [](const std::string &) {};
            sx.tick(100.0, snd);
            V in = V::Object();
            in.set("id", V::Str("123"));
            in.set("st", V::Str("ok"));
            in.set("size", V::Int(c.size));
            in.set("crc", V::Int(0));
            in.set("ch", V::Int(c.ch));
            try
            {
                sx.feed(proto::pack(proto::T_SXI, in), snd);
            }
            catch (const std::exception &)
            {
                threw = true;
            }
        }
        std::error_code ec;
        bool has_part = std::filesystem::exists(part, ec);
        uint64_t psz = has_part ? (uint64_t)std::filesystem::file_size(part, ec) : 0;
        bool pass = c.ok ? (!threw && has_part && psz == (uint64_t)c.size) : (threw && !has_part);
        std::printf("%s sx info size=%lld ch=%lld threw=%d part=%d size_on_disk=%llu\n", pass ? "PASS" : "FAIL",
                    (long long)c.size, (long long)c.ch, threw ? 1 : 0, has_part ? 1 : 0, (unsigned long long)psz);
        if (!pass)
            ++bad;
    }
    fz::env().reset();
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && std::string(argv[1]) == "--selftest")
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
