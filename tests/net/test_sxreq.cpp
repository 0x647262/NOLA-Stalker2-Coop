#include "s2r_net.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace s2r;

static int fails = 0;
static void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++fails;
}
static void put(const fs::path& p, const std::string& d)
{
    std::ofstream f(p, std::ios::binary);
    f << d;
}
static std::string get(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

int main()
{
    fs::path d = fs::temp_directory_path() / "s2r_sxreq_test";
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    fs::path req = d / "sx_req.txt";
    put(req, "91760000000001\n");
    std::vector<std::string> said;
    std::vector<std::string> sent;
    proto::SaveXfer::Send send = [&](const std::string& b) { sent.push_back(b); };
    {
        proto::SaveXfer sx(d.wstring() + L"\\", [&](const std::string& s) { said.push_back(s); });
        check(!fs::exists(req), "relay start removes a request left by an earlier run");
        check(!said.empty() && said.back().find("91760000000001") != std::string::npos, "relay start says which stale request it removed");

        sx.tick(100.0, send);
        js::V o = js::V::Object();
        o.set("id", js::V::Str("91792417733373"));
        js::V r = js::V::Arr();
        js::V pr = js::V::Arr();
        pr.a.push_back(js::V::Int(0));
        pr.a.push_back(js::V::Int(63));
        r.a.push_back(pr);
        o.set("r", r);
        std::string w = proto::pack(proto::T_SXW, o);
        sx.feed(w, send);
        check(get(req).rfind("91792417733373", 0) == 0, "a client want writes sx_req.txt");
        sx.tick(105.0, send);
        sx.feed(w, send);
        sx.tick(109.0, send);
        check(fs::exists(req), "client still asking (want 4 s ago): request kept");
        sx.tick(116.0, send);
        check(!fs::exists(req), "no want for 11 s: request dropped from sx_req.txt");
        check(said.back().find("dropped") != std::string::npos, "drop is logged");

        sx.feed(w, send);
        put(req, "91799999999999\n");
        sx.tick(130.0, send);
        check(get(req) == "91799999999999\n", "a newer request written by someone else is not removed");
    }
    {
        fs::remove(req, ec);
        size_t n = said.size();
        proto::SaveXfer sx(d.wstring() + L"\\", [&](const std::string& s) { said.push_back(s); });
        check(said.size() == n, "relay start with no request file: nothing said");
    }
    {
        fs::remove_all(d, ec);
        fs::create_directories(d);
        const std::string id = "91792417733373";
        std::vector<std::string> said2, sent2;
        proto::SaveXfer::Send send2 = [&](const std::string& x) { sent2.push_back(x); };
        proto::SaveXfer sx2(d.wstring() + L"\\", [&](const std::string& s) { said2.push_back(s); });
        put(d / "sx_want.txt", id + "\n");
        sx2.tick(1.0, send2);
        js::V info = js::V::Object();
        info.set("id", js::V::Str(id));
        info.set("st", js::V::Str("ok"));
        info.set("size", js::V::Int(3000));
        info.set("crc", js::V::Int(0));
        info.set("ch", js::V::Int(1100));
        sx2.feed(proto::pack(proto::T_SXI, info), send2);
        check(sx2.stats.n == 3 && sx2.stats.got == 0, "sx setup reports three chunks");

        auto chunk = [&](uint64_t wid, uint32_t i, std::string payload) {
            std::string x(16, '\0');
            x[3] = (char)proto::T_SXC;
            for (int s = 0; s < 8; ++s) x[4 + s] = (char)((wid >> (8 * s)) & 0xFF);
            for (int s = 0; s < 4; ++s) x[12 + s] = (char)((i >> (8 * s)) & 0xFF);
            x += std::move(payload);
            return x;
        };
        const uint64_t wid = 91792417733373ULL;
        sx2.feed(chunk(wid, 0, std::string(1100, 'A')), send2);
        sx2.feed(chunk(wid, 0, std::string(1100, 'A')), send2);
        sx2.feed(chunk(wid + 1, 1, std::string(1100, 'B')), send2);
        check(sx2.stats.dup == 1, "duplicate chunk is counted");
        check(sx2.stats.stale == 1, "wrong request id is counted");
        sx2.feed(chunk(wid, 1, std::string(1100, 'B')), send2);
        check(sx2.stats.got == 2, "accepted chunks advance progress");
        sx2.feed(chunk(wid, 2, std::string(800, 'C')), send2);
        check(sx2.stats.crc_retry == 1, "CRC failure resets the chunk map");
        // Truncated chunk must be rejected without advancing got.
        sx2.feed(chunk(wid, 0, std::string(100, 'A')), send2);
        check(sx2.stats.got == 0, "truncated chunk rejected");
        // Zero-size SaveXfer info must be rejected.
        js::V zinfo = js::V::Object();
        zinfo.set("id", js::V::Str(id));
        zinfo.set("st", js::V::Str("ok"));
        zinfo.set("size", js::V::Int(0));
        zinfo.set("crc", js::V::Int(0));
        zinfo.set("ch", js::V::Int(1100));
        sx2.feed(proto::pack(proto::T_SXI, zinfo), send2);
        check(sx2.stats.n == 3, "zero-size SaveXfer info rejected");
    }
    {
        // z::decompress max_out bomb cap
        std::string big(65536, '\0');
        std::string comp = z::compress(big);
        std::string out;
        check(!z::decompress(comp, out, nullptr, 4096), "z::decompress rejects output exceeding max_out");
        check(z::decompress(comp, out, nullptr, 65536) && out.size() == 65536, "z::decompress accepts output within max_out");
    }
    {
        // Decision 3: Sender::split_n strips #MH safely inside parsed x1 and vx1 JSON strings.
        js::V doc = js::V::Object();
        doc.set("v", js::V::Int(2));
        doc.set("t", js::V::Real(10.0));
        doc.set("sid", js::V::Str("s1"));
        doc.set("x1", js::V::Str("#NN:t1#MH:F;a=1;b=2;"));
        js::V vx1 = js::V::Arr();
        vx1.a.push_back(js::V::Str("#NN:v0#MH:F;v0=1;#AS:1"));
        vx1.a.push_back(js::V::Str("#MH:F;v1=2;"));
        doc.set("vx1", vx1);
        std::string raw = js::dumps(doc, true);
        proto::Sender snd;
        proto::AppCache ac;
        std::vector<const proto::AppCache*> haves{&ac, &ac, &ac};
        std::vector<std::string> common, hdrs;
        std::string msg;
        std::vector<std::string> strip{"MH"};
        auto err = snd.split_n(raw, 10.0, haves, common, hdrs, msg, &strip);
        check(err == proto::Sender::Err::none && hdrs.size() == 3, "split_n with strip_tags produces 3 valid headers");
        for (size_t i = 0; i < hdrs.size(); ++i)
        {
            uint8_t typ = 0;
            js::V h;
            std::string uerr;
            bool ok = proto::unpack(hdrs[i], typ, h, uerr) == proto::Unpack::ok && typ == proto::T_HDR;
            const js::V* px1 = ok ? h.get("x1") : nullptr;
            if (i == 0) check(px1 && px1->s == "#NN:t1", "view 0 header stripped trailing #MH from x1 safely");
            if (i == 1) check(px1 && px1->s == "#NN:v0#AS:1", "view 1 header stripped #MH from vx1[0] safely");
            if (i == 2) check(px1 && px1->s.empty(), "view 2 header stripped entire #MH from vx1[1] safely");
        }
    }
    fs::remove_all(d, ec);
    std::printf("%s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
