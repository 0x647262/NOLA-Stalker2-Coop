#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "s2r_net_internal.h"
#include "nola_zlib.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace proto = s2r::proto;
namespace js = s2r::js;
namespace bin = s2r::bin;
namespace disc = s2r::disc;
namespace z = s2r::z;
using s2r::clock_s;
using s2r::Config;
using s2r::CRx;
using s2r::HelloMsg;
using s2r::Hub;
using s2r::Net;
using s2r::pack_hello;
using s2r::parse_hello;
using s2r::relay_tags_d1;
using s2r::Roster;
using s2r::Stats;

// The per-frame stats copy must not carry the peer id strings; they are read through Net::peer_link.
template <class T>
concept HasViewLink = requires(T s) { s.view_link; };
static_assert(!HasViewLink<Stats>);

static int fails = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++fails;
}
static void put(const fs::path &p, const std::string &d)
{
    std::ofstream f(p, std::ios::binary);
    f << d;
}
static std::string get(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

// One '#TAG:payload' string is read by several relay-side readers; each keeps its own rule for a '#' inside a
// payload. These pins fix every reader's behaviour on the same awkward inputs.
static std::string sizes_str(std::string_view x1)
{
    std::string o;
    for (auto &kv : proto::x1_tag_sizes(x1))
        o += kv.first + "=" + std::to_string(kv.second) + ";";
    return o;
}
static std::string lanes_str(std::string_view x1)
{
    const std::unordered_map<std::string, uint8_t> lanes{{"AB", 0}, {"CD", 2}};
    std::string p0;
    std::vector<std::pair<std::string, std::string>> p1, p2;
    proto::split_x1_lanes(x1, &lanes, p0, p1, p2);
    std::string o = "p0[" + p0 + "]";
    for (auto &kv : p1)
        o += " p1[" + kv.first + "=" + kv.second + "]";
    for (auto &kv : p2)
        o += " p2[" + kv.first + "=" + kv.second + "]";
    return o;
}
static std::string assembled_str(const std::string &body)
{
    js::V hdr = js::V::Object();
    hdr.set("sid", js::V::Str("x1pin"));
    hdr.set("f", js::V::Int(1));
    hdr.set("t", js::V::Real(1.0));
    hdr.set("x", js::V::Real(0.0));
    hdr.set("y", js::V::Real(0.0));
    hdr.set("z", js::V::Real(0.0));
    hdr.set("frag", js::V::Int(4));
    hdr.set("x1", js::V::Str("#H:h"));
    hdr.set("ids", js::V::Arr());
    proto::Assembler rx;
    std::string err;
    rx.feed(proto::pack(proto::T_HDR, hdr), 1.0, err);
    if (rx.feed(proto::pack_x1_lane(proto::T_X1_P1, 1, body), 1.1, err) != proto::Assembler::Err::none)
        return "ERR";
    const js::V *h = rx.hdr();
    const js::V *x = h ? h->get("x1") : nullptr;
    return x ? x->s : "NOHDR";
}
static void x1_frame_rules()
{
    // Tag sizes: a payload runs to the next '#TAG:' header, so a bare '#' stays inside it.
    check(sizes_str("#AB:x#y") == "AB=3;", "x1 sizes: '#' inside a payload belongs to the payload");
    check(sizes_str("#AB:#") == "AB=1;", "x1 sizes: a lone '#' payload counts one byte");
    check(sizes_str("#AB:x#CD:z") == "AB=1;CD=1;", "x1 sizes: a header ends the previous payload");
    check(sizes_str("#AB:") == "AB=0;", "x1 sizes: empty payload has size 0");
    check(sizes_str("#AB x") == "", "x1 sizes: missing ':' is not a frame");
    check(sizes_str("#AB:1#CD:2") == "AB=1;CD=1;", "x1 sizes: back-to-back frames");
    check(sizes_str("lead#AB:x") == "AB=1;", "x1 sizes: leading text is skipped");
    check(sizes_str("#aB:x") == "" && sizes_str("#:x") == "" && sizes_str("#1B:x") == "",
          "x1 sizes: tag must be [A-Z][A-Z0-9]*");
    check(sizes_str("#AB:x#y#CD:z") == "AB=3;CD=1;", "x1 sizes: stray '#' then header");
    check(sizes_str("#AB:x#") == "AB=2;", "x1 sizes: trailing '#' stays in the payload");
    check(sizes_str("#A#B:q") == "B=1;", "x1 sizes: header after a tagless '#'");

    // Relay filter: a frame ends at the next '#' of any kind, so the payload is cut at a stray '#'.
    const std::set<std::string> ab{"AB"}, cd{"CD"}, abcd{"AB", "CD"}, abw{"AB", "@W"};
    check(s2r::x1_relay("#AB:x#y", ab) == "#AB:x", "x1 relay: '#' inside a payload cuts the frame");
    check(s2r::x1_relay("#AB:#", ab) == "#AB:", "x1 relay: lone '#' payload is cut to empty");
    check(s2r::x1_relay("#AB:x#CD:z", ab) == "#AB:x" && s2r::x1_relay("#AB:x#CD:z", cd) == "#CD:z",
          "x1 relay: keeps only the listed tags");
    check(s2r::x1_relay("#AB:", ab) == "#AB:", "x1 relay: empty payload is kept");
    check(s2r::x1_relay("#AB x", ab).empty(), "x1 relay: missing ':' is not a frame");
    check(s2r::x1_relay("#AB:1#CD:2", abcd) == "#AB:1#CD:2", "x1 relay: back-to-back frames");
    check(s2r::x1_relay("#AB:x#y#CD:z", abcd) == "#AB:x#CD:z", "x1 relay: text after a stray '#' is dropped");
    check(s2r::x1_relay("lead#AB:x", ab) == "#AB:x" && s2r::x1_relay("lead#AB:x", abw) == "lead#AB:x",
          "x1 relay: leading text only with the @W pseudo tag");
    check(s2r::x1_relay("#aB:x", abw).empty() && s2r::x1_relay("#:x", abw).empty() &&
              s2r::x1_relay("#1B:x", abw).empty(),
          "x1 relay: tag must be [A-Z][A-Z0-9]*");
    check(s2r::x1_relay("#AB:x#", ab) == "#AB:x", "x1 relay: trailing '#' is cut");
    check(s2r::x1_relay("lead#y#AB:x", abw) == "lead#AB:x", "x1 relay: lead ends at the first '#'");

    // Lane splitter: payload runs to the next header, the lead is the text before the first header.
    check(lanes_str("#AB:x#y") == "p0[#AB:x#y]", "x1 lanes: '#' inside a lane-0 payload is forwarded");
    check(lanes_str("#AB:#") == "p0[#AB:#]", "x1 lanes: lone '#' payload is forwarded");
    check(lanes_str("#AB:x#CD:z") == "p0[#AB:x] p2[CD=z]", "x1 lanes: header splits lanes");
    check(lanes_str("#AB:") == "p0[#AB:]", "x1 lanes: empty lane-0 payload");
    check(lanes_str("#ZZ:") == "p0[] p1[ZZ=]", "x1 lanes: empty lane-1 payload is kept");
    check(lanes_str("#AB x") == "p0[#AB x]", "x1 lanes: no header means all of it is lane 0");
    check(lanes_str("lead#AB:x") == "p0[lead#AB:x]", "x1 lanes: lead stays in lane 0");
    check(lanes_str("lead#CD:x") == "p0[lead] p2[CD=x]", "x1 lanes: lead before a lane-2 frame");
    check(lanes_str("#AB:x#y#CD:z") == "p0[#AB:x#y] p2[CD=z]", "x1 lanes: stray '#' stays with the lane-0 frame");
    check(lanes_str("#CD:x#aB:y") == "p0[] p2[CD=x#aB:y]", "x1 lanes: a lowercase tag is payload");
    check(lanes_str("#AB:x#") == "p0[#AB:x#]", "x1 lanes: trailing '#' is forwarded");
    check(lanes_str("#CD:1#ZZ:2") == "p0[] p1[ZZ=2] p2[CD=1]", "x1 lanes: back-to-back frames");
    check(lanes_str("") == "p0[]", "x1 lanes: empty input");
    check(lanes_str("#:x") == "p0[#:x]" && lanes_str("#1B:x") == "p0[#1B:x]", "x1 lanes: bad tag is lead text");
    check(lanes_str("#CD:#") == "p0[] p2[CD=#]", "x1 lanes: lone '#' payload on lane 2");

    // Assembler: tags are rebuilt in sorted order, an empty payload erases, lead text is not kept.
    check(assembled_str("#AB:x#y") == "#H:h#AB:x#y", "x1 assembler: '#' inside a payload is kept");
    check(assembled_str("#AB:#") == "#H:h#AB:#", "x1 assembler: lone '#' payload is kept");
    check(assembled_str("#AB:x#CD:z") == "#H:h#AB:x#CD:z", "x1 assembler: two frames");
    check(assembled_str("#AB:") == "#H:h", "x1 assembler: empty payload erases the tag");
    check(assembled_str("#AB x") == "#H:h", "x1 assembler: missing ':' adds nothing");
    check(assembled_str("lead#AB:x") == "#H:h#AB:x", "x1 assembler: lead is dropped");
    check(assembled_str("#AB:x#y#CD:z") == "#H:h#AB:x#y#CD:z", "x1 assembler: stray '#' stays with its frame");
    check(assembled_str("#AB:x#") == "#H:h#AB:x#", "x1 assembler: trailing '#' is kept");
    check(assembled_str("#aB:x") == "#H:h" && assembled_str("#:x") == "#H:h" && assembled_str("#1B:x") == "#H:h",
          "x1 assembler: tag must be [A-Z][A-Z0-9]*");
    check(assembled_str("#CD:2#AB:1") == "#H:h#AB:1#CD:2", "x1 assembler: sorted by tag");
    check(assembled_str("#AB:1#AB:2") == "#H:h#AB:2", "x1 assembler: last duplicate wins");

    // Urgency reads frames with the lane splitter's end rule: the lead (cut at the first header, so a stray '#' stays
    // in it) never counts, only a frame on the fast lane does.
    check(lanes_str("a#b#K:1") == "p0[a#b] p1[K=1]", "x1 lanes: a stray '#' stays in the lead");
    check(!s2r::x1_has_urgent_tag("a#b#K:1", nullptr) && !s2r::x1_has_urgent_tag("a#b", nullptr) &&
              s2r::x1_has_urgent_tag("#H:x", nullptr) && !s2r::x1_has_urgent_tag("a#K:1", nullptr) &&
              s2r::x1_has_urgent_tag("a#b#H:x", nullptr) && !s2r::x1_has_urgent_tag("", nullptr),
          "x1 urgency: a stray '#' in the lead is not a fast-lane frame");
    {
        // Urgent exactly when the lane splitter puts a frame, rather than lead text, on the fast lane.
        const std::unordered_map<std::string, uint8_t> lanes{{"AB", 0}, {"CD", 2}};
        const char *const inputs[] = {"",           "x",         "a#b",         "a#b#K:1",  "a#b#H:",
                                      "#H:x",       "a#K:1",     "a#b#AB:1",    "#AB:",     "#AB:1#K:2",
                                      "#K:1#AB:y",  "a#AB#AB:1", "#K:1#b#AB:1", "a#b#CD:1", "a#b#c#CD:1#K:2",
                                      "#K:1#H:x#b", "#:x#AB:1",  "a##AB:1",     "#ab:1#AB", "lead#K:1#CD:2#"};
        for (const auto *m : {static_cast<const std::unordered_map<std::string, uint8_t> *>(nullptr), &lanes})
            for (const char *in : inputs)
            {
                std::string p0;
                std::vector<std::pair<std::string, std::string>> p1, p2;
                proto::split_x1_lanes(in, m, p0, p1, p2);
                const bool want = p0.size() > nola::x1::lead(in, nola::x1::End::next_header).size();
                check(s2r::x1_has_urgent_tag(in, m) == want,
                      (std::string("x1 urgency matches the lane split: [") + in + "]" + (m ? " lanes" : "")).c_str());
            }
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    x1_frame_rules();
    fs::path d = fs::temp_directory_path() / "s2r_sxreq_test";
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    fs::path req = d / "sx_req.txt";
    put(req, "91760000000001\n");
    std::vector<std::string> said;
    std::vector<std::string> sent;
    proto::SaveXfer::Send send = [&](const std::string &b) { sent.push_back(b); };
    {
        proto::SaveXfer sx(d.wstring() + L"\\", [&](const std::string &s) { said.push_back(s); });
        check(!fs::exists(req), "relay start removes a request left by an earlier run");
        check(!said.empty() && said.back().find("91760000000001") != std::string::npos,
              "relay start says which stale request it removed");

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
        proto::SaveXfer sx(d.wstring() + L"\\", [&](const std::string &s) { said.push_back(s); });
        check(said.size() == n, "relay start with no request file: nothing said");
    }
    {
        fs::remove_all(d, ec);
        fs::create_directories(d);
        const std::string id = "91792417733373";
        std::vector<std::string> said2, sent2;
        proto::SaveXfer::Send send2 = [&](const std::string &x) { sent2.push_back(x); };
        proto::SaveXfer sx2(d.wstring() + L"\\", [&](const std::string &s) { said2.push_back(s); });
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
            for (int s = 0; s < 8; ++s)
                x[4 + s] = (char)((wid >> (8 * s)) & 0xFF);
            for (int s = 0; s < 4; ++s)
                x[12 + s] = (char)((i >> (8 * s)) & 0xFF);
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
        check(z::decompress(comp, out, nullptr, 65536) && out.size() == 65536,
              "z::decompress accepts output within max_out");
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
        std::vector<const proto::AppCache *> haves{&ac, &ac, &ac};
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
            const js::V *px1 = ok ? h.get("x1") : nullptr;
            if (i == 0)
                check(px1 && px1->s == "#NN:t1", "view 0 header stripped trailing #MH from x1 safely");
            if (i == 1)
                check(px1 && px1->s == "#NN:v0#AS:1", "view 1 header stripped #MH from vx1[0] safely");
            if (i == 2)
                check(px1 && px1->s.empty(), "view 2 header stripped entire #MH from vx1[1] safely");
        }
    }
    {
        // T2a: SaveXfer over a 256 KB/s throttled link (with 40 ms one-way latency) completes with dup / recv < 0.15
        // and bounded in-flight.
        fs::path dh = d / "t2a_h", dc = d / "t2a_c";
        fs::remove_all(dh, ec);
        fs::remove_all(dc, ec);
        fs::create_directories(dh);
        fs::create_directories(dc);
        const std::string id = "770011";
        std::mt19937_64 rng(42);
        std::string body(256 * 1024, '\0');
        for (char &ch : body)
            ch = (char)(rng() & 0xFF);
        std::string pkg = "S2SX v=1 id=" + id + " save=t2a\n" + body;
        put(dh / "sx_out.pkg", pkg);
        put(dc / "sx_want.txt", id + "\n");

        std::vector<std::string> sh_log, sc_log;
        proto::SaveXfer sxh(dh.wstring() + L"\\", [&](const std::string &s) { sh_log.push_back(s); });
        proto::SaveXfer sxc(dc.wstring() + L"\\", [&](const std::string &s) { sc_log.push_back(s); });

        struct WirePkt
        {
            double deliver_at;
            std::string data;
        };
        std::deque<WirePkt> h2c, c2h;
        double h_free_at = 0.0;
        const double rate_bps = 256.0 * 1024.0;
        const double rtt_half = 0.04;
        double now = 1.0;
        uint64_t max_asked = 0;

        proto::SaveXfer::SendOk h_send = [&](const std::string &dg) -> bool {
            double start = std::max(now, h_free_at);
            double dur = (double)dg.size() / rate_bps;
            h_free_at = start + dur;
            h2c.push_back({h_free_at + rtt_half, dg});
            return true;
        };
        proto::SaveXfer::SendOk c_send = [&](const std::string &dg) -> bool {
            c2h.push_back({now + rtt_half, dg});
            return true;
        };

        bool completed = false;
        double done_at = 0.0;
        for (int step = 0; step < 4000; ++step)
        {
            now = 1.0 + step * 0.01;
            while (!c2h.empty() && c2h.front().deliver_at <= now)
            {
                std::string dg = std::move(c2h.front().data);
                c2h.pop_front();
                sxh.feed_checked(dg, h_send);
            }
            while (!h2c.empty() && h2c.front().deliver_at <= now)
            {
                std::string dg = std::move(h2c.front().data);
                h2c.pop_front();
                sxc.feed_checked(dg, c_send);
            }
            sxh.tick_checked(now, h_send);
            sxc.tick_checked(now, c_send);
            if (sxc.stats.asked > max_asked)
                max_asked = sxc.stats.asked;
            if (sxc.stats.done >= 1)
            {
                completed = true;
                done_at = now;
                break;
            }
        }
        double dup_ratio = sxc.stats.recv ? (double)sxc.stats.dup / (double)sxc.stats.recv : 1.0;
        std::printf("  [T2a 256KB/s] done=%d dur=%.2fs recv=%llu dup=%llu dup/recv=%.3f max_asked=%llu\n",
                    (int)completed, done_at - 1.0, (unsigned long long)sxc.stats.recv,
                    (unsigned long long)sxc.stats.dup, dup_ratio, (unsigned long long)max_asked);
        check(completed && get(dc / "sx_in.pkg") == pkg, "T2a: 256 KB/s throttled SaveXfer completes byte-identical");
        check(dup_ratio < 0.15 && max_asked <= (uint64_t)proto::SX_WIN,
              "T2a: 256 KB/s throttled SaveXfer dup/recv < 0.15 and inflight <= SX_WIN");
    }
    {
        // T2b: SaveXfer under send-limit backpressure (sender buffer holds 20 KB, rejects overflow like
        // k_EResultLimitExceeded) backs off and completes with dup / recv < 0.15.
        fs::path dh = d / "t2b_h", dc = d / "t2b_c";
        fs::remove_all(dh, ec);
        fs::remove_all(dc, ec);
        fs::create_directories(dh);
        fs::create_directories(dc);
        const std::string id = "770022";
        std::mt19937_64 rng(99);
        std::string body(180 * 1024, '\0');
        for (char &ch : body)
            ch = (char)(rng() & 0xFF);
        std::string pkg = "S2SX v=1 id=" + id + " save=t2b\n" + body;
        put(dh / "sx_out.pkg", pkg);
        put(dc / "sx_want.txt", id + "\n");

        proto::SaveXfer sxh(dh.wstring() + L"\\", [](const std::string &) {});
        proto::SaveXfer sxc(dc.wstring() + L"\\", [](const std::string &) {});

        struct WirePkt
        {
            double deliver_at;
            std::string data;
        };
        std::deque<WirePkt> h2c, c2h;
        double h_free_at = 0.0;
        const double rate_bps = 256.0 * 1024.0;
        const double buf_cap_s =
            (20.0 * 1024.0) / rate_bps; // 20 KB send buffer -> triggers backpressure on initial 32-chunk burst
        const double rtt_half = 0.025;
        double now = 1.0;
        uint64_t rejected = 0;

        proto::SaveXfer::SendOk h_send = [&](const std::string &dg) -> bool {
            double queued_s = std::max(0.0, h_free_at - now);
            double dur = (double)dg.size() / rate_bps;
            if (queued_s + dur > buf_cap_s)
            {
                ++rejected;
                return false;
            }
            double start = std::max(now, h_free_at);
            h_free_at = start + dur;
            h2c.push_back({h_free_at + rtt_half, dg});
            return true;
        };
        proto::SaveXfer::SendOk c_send = [&](const std::string &dg) -> bool {
            c2h.push_back({now + rtt_half, dg});
            return true;
        };

        bool completed = false;
        double done_at = 0.0;
        for (int step = 0; step < 6000; ++step)
        {
            now = 1.0 + step * 0.01;
            while (!c2h.empty() && c2h.front().deliver_at <= now)
            {
                std::string dg = std::move(c2h.front().data);
                c2h.pop_front();
                sxh.feed_checked(dg, h_send);
            }
            while (!h2c.empty() && h2c.front().deliver_at <= now)
            {
                std::string dg = std::move(h2c.front().data);
                h2c.pop_front();
                sxc.feed_checked(dg, c_send);
            }
            sxh.tick_checked(now, h_send);
            sxc.tick_checked(now, c_send);
            if (sxc.stats.done >= 1)
            {
                completed = true;
                done_at = now;
                break;
            }
        }
        double dup_ratio = sxc.stats.recv ? (double)sxc.stats.dup / (double)sxc.stats.recv : 1.0;
        std::printf("  [T2b backpressure] done=%d dur=%.2fs recv=%llu dup=%llu dup/recv=%.3f rej=%llu\n",
                    (int)completed, done_at - 1.0, (unsigned long long)sxc.stats.recv,
                    (unsigned long long)sxc.stats.dup, dup_ratio, (unsigned long long)rejected);
        check(completed && get(dc / "sx_in.pkg") == pkg && rejected > 0,
              "T2b: backpressure SaveXfer handles send-limit rejections and completes byte-identical");
        check(dup_ratio < 0.15, "T2b: backpressure SaveXfer keeps dup/recv < 0.15");
    }
    {
        // T2c: Fast LAN UDP-like link keeps >= 1 MB/s throughput intact with zero duplicates.
        fs::path dh = d / "t2c_h", dc = d / "t2c_c";
        fs::remove_all(dh, ec);
        fs::remove_all(dc, ec);
        fs::create_directories(dh);
        fs::create_directories(dc);
        const std::string id = "770033";
        std::mt19937_64 rng(7);
        std::string body(512 * 1024, '\0');
        for (char &ch : body)
            ch = (char)(rng() & 0xFF);
        std::string pkg = "S2SX v=1 id=" + id + " save=t2c\n" + body;
        put(dh / "sx_out.pkg", pkg);
        put(dc / "sx_want.txt", id + "\n");

        proto::SaveXfer sxh(dh.wstring() + L"\\", [](const std::string &) {});
        proto::SaveXfer sxc(dc.wstring() + L"\\", [](const std::string &) {});
        struct WirePkt
        {
            double deliver_at;
            std::string data;
        };
        std::deque<WirePkt> h2c, c2h;
        double now = 1.0;
        proto::SaveXfer::SendOk h_send = [&](const std::string &dg) -> bool {
            h2c.push_back({now + 0.002, dg});
            return true;
        };
        proto::SaveXfer::SendOk c_send = [&](const std::string &dg) -> bool {
            c2h.push_back({now + 0.002, dg});
            return true;
        };
        bool completed = false;
        double done_at = 0.0;
        for (int step = 0; step < 1000; ++step)
        {
            now = 1.0 + step * 0.01;
            while (!c2h.empty() && c2h.front().deliver_at <= now)
            {
                std::string dg = std::move(c2h.front().data);
                c2h.pop_front();
                sxh.feed_checked(dg, h_send);
            }
            while (!h2c.empty() && h2c.front().deliver_at <= now)
            {
                std::string dg = std::move(h2c.front().data);
                h2c.pop_front();
                sxc.feed_checked(dg, c_send);
            }
            sxh.tick_checked(now, h_send);
            sxc.tick_checked(now, c_send);
            if (sxc.stats.done >= 1)
            {
                completed = true;
                done_at = now;
                break;
            }
        }
        double dur = std::max(0.001, done_at - 1.0);
        double mbps = (double)pkg.size() / (1024.0 * 1024.0 * dur);
        std::printf("  [T2c fast LAN] done=%d dur=%.3fs rate=%.2f MiB/s dup=%llu\n", (int)completed, dur, mbps,
                    (unsigned long long)sxc.stats.dup);
        check(completed && get(dc / "sx_in.pkg") == pkg && mbps >= 1.0 && sxc.stats.dup == 0,
              "T2c: fast LAN SaveXfer >= 1 MiB/s with 0 duplicates");
    }
    {
        // T4: PROTO=2 fragments packets > MTU_SAFE (1150 B) immediately before any client RX (0 over_mtu).
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        SOCKET rx = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        int al = sizeof(a);
        bind(rx, reinterpret_cast<sockaddr *>(&a), sizeof(a));
        getsockname(rx, reinterpret_cast<sockaddr *>(&a), &al);
        int rx_port = ntohs(a.sin_port);
        u_long nb = 1;
        ioctlsocket(rx, FIONBIO, &nb);

        SOCKET tmp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in b{};
        b.sin_family = AF_INET;
        b.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        b.sin_port = 0;
        int bl = sizeof(b);
        bind(tmp, reinterpret_cast<sockaddr *>(&b), sizeof(b));
        getsockname(tmp, reinterpret_cast<sockaddr *>(&b), &bl);
        int tx_port = ntohs(b.sin_port);
        closesocket(tmp);

        fs::path d4 = d / "t4_frag";
        fs::remove_all(d4, ec);
        fs::create_directories(d4);
        Config cfg;
        cfg.role = "host";
        cfg.listen = tx_port;
        cfg.peer_host = "127.0.0.1";
        cfg.peer_port = rx_port;
        cfg.dir = d4.wstring() + L"\\";
        cfg.loop_ms = 5;
        cfg.files = false;
        Net net;
        bool started = net.start(cfg, [](const std::string &) {});

        // Build a snapshot with a large uncompressible x1 tag so the compressed T_HDR exceeds MTU_SAFE (1150 B).
        std::mt19937_64 rng(2026);
        static const char kAlpha[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
        std::string payload = "#BG:";
        for (int i = 0; i < 3200; ++i)
            payload.push_back(kAlpha[rng() % (sizeof(kAlpha) - 1)]);
        js::V doc = js::V::Object();
        doc.set("v", js::V::Int(proto::PROTO));
        doc.set("sid", js::V::Str("t4-host"));
        doc.set("f", js::V::Int(1));
        doc.set("t", js::V::Real(1.0));
        doc.set("x1", js::V::Str(payload));
        doc.set("need", js::V::Str(""));
        doc.set("apps", js::V::Arr());
        doc.set("npcs", js::V::Arr());
        net.put_out(js::dumps(doc, true));

        proto::FragRing ring;
        std::string reasm;
        int frag_dgs = 0;
        size_t max_wire = 0;
        bool got_full = false;
        std::vector<char> rbuf(65536);
        double t0 = clock_s();
        while (clock_s() - t0 < 2.0 && !got_full)
        {
            sockaddr_in from{};
            int fl = sizeof(from);
            int r = recvfrom(rx, rbuf.data(), (int)rbuf.size(), 0, reinterpret_cast<sockaddr *>(&from), &fl);
            if (r > 0)
            {
                std::string_view dg(rbuf.data(), (size_t)r);
                max_wire = std::max(max_wire, dg.size());
                if (proto::is_frag(dg))
                {
                    ++frag_dgs;
                    if (ring.feed(dg, clock_s(), reasm) == 1)
                        got_full = true;
                }
            }
            else
                Sleep(2);
        }
        Stats st = net.stats();
        net.stop();
        closesocket(rx);
        uint8_t typ = 0;
        js::V hdr;
        std::string uerr;
        bool hdr_ok = got_full && proto::unpack(reasm, typ, hdr, uerr) == proto::Unpack::ok && typ == proto::T_HDR &&
                      hdr.get("x1") && hdr.get("x1")->s == payload;
        std::printf(
            "  [T4 pre-handshake frag] started=%d frag_dgs=%d max_wire=%zu reasm=%zu over_mtu=%llu frag_tx=%llu\n",
            (int)started, frag_dgs, max_wire, reasm.size(), (unsigned long long)st.big,
            (unsigned long long)st.frag_tx_msg);
        check(started && frag_dgs >= 2 && max_wire <= proto::MTU_SAFE && reasm.size() > proto::MTU_SAFE && hdr_ok &&
                  st.big == 0 && st.frag_tx_msg >= 1,
              "T4: PROTO=2 fragments > MTU_SAFE (1150 B) immediately before any client RX with 0 over_mtu");
    }
    // T5: End-to-end live UDP netbin=1 (unfragmented T_HDR + T_NPCB + T_STR) and live rollback to netbin=0 parity.
    {
        WSADATA wd{};
        WSAStartup(MAKEWORD(2, 2), &wd);
        auto pick_port = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        int hport = pick_port();
        int cport = pick_port();

        fs::path hd = d / "t5_h", cd = d / "t5_c";
        fs::create_directories(hd);
        fs::create_directories(cd);

        Config hc;
        hc.role = "host";
        hc.listen = hport;
        hc.peer_host = "127.0.0.1";
        hc.peer_port = cport;
        hc.dir = hd.wstring();
        hc.loop_ms = 5;
        hc.local_only = true;
        hc.netbin = true;

        Config cc = hc;
        cc.role = "client";
        cc.listen = cport;
        cc.peer_port = hport;
        cc.dir = cd.wstring();

        Net host, client;
        bool hok = host.start(hc, [](const std::string &) {});
        bool cok = client.start(cc, [](const std::string &) {});
        check(hok && cok, "T5: host and client started with netbin=1");

        // Client sends its position so Host computes per-recipient distance from Client
        {
            js::V cdoc = js::V::Object();
            cdoc.set("v", js::V::Int(proto::PROTO));
            cdoc.set("sid", js::V::Str("t5-cli"));
            cdoc.set("f", js::V::Int(1));
            cdoc.set("t", js::V::Real(1.0));
            cdoc.set("x", js::V::Real(0.0));
            cdoc.set("y", js::V::Real(0.0));
            cdoc.set("z", js::V::Real(0.0));
            cdoc.set("x1", js::V::Str("#H:client,v37,b205,Medium,cli1"));
            cdoc.set("need", js::V::Str(""));
            cdoc.set("apps", js::V::Arr());
            cdoc.set("npcs", js::V::Arr());
            client.put_out(js::dumps(cdoc, true));
        }
        Sleep(40);

        // Build a large Host #NN:/#NL: snapshot (18 NPCs -> >2 KB ASCII)
        std::string nn = "#H:host,v37,b205,Medium,hst1#SH:fire1#NN:t555001;r12000;h4";
        std::string nl = "#NL:";
        for (int i = 1; i <= 18; ++i)
        {
            char row[256];
            std::snprintf(row, sizeof row, ";%d,1,%d,%d,%d,0,%d,50,-20,1,9000,1234abcd,2,1,5,1,0,0,0,0,Bandit_T5_%d",
                          1000 + i, 50000 + i, i * 150, i * 50, (i * 20) % 360, i % 3);
            nn += row;
            if (i > 1)
                nl += ";";
            nl += std::to_string(1000 + i) + "=Body:/Game/Look/Suit_" + std::to_string(i % 2) +
                  "|Head:/Game/Look/Helm_" + std::to_string(i % 2);
        }
        std::string full_x1 = nn + nl;

        auto send_host_frame = [&](int fnum, double ts, const std::string &x1s) {
            js::V doc = js::V::Object();
            doc.set("v", js::V::Int(proto::PROTO));
            doc.set("sid", js::V::Str("t5-host"));
            doc.set("f", js::V::Int(fnum));
            doc.set("t", js::V::Real(ts));
            doc.set("x", js::V::Real(0.0));
            doc.set("y", js::V::Real(0.0));
            doc.set("z", js::V::Real(0.0));
            doc.set("x1", js::V::Str(x1s));
            doc.set("need", js::V::Str(""));
            doc.set("apps", js::V::Arr());
            doc.set("npcs", js::V::Arr());
            host.put_out(js::dumps(doc, true));
        };

        send_host_frame(1, 2.0, full_x1);

        uint64_t seq = 0;
        std::string got_txt;
        bool saw_p1 = false, saw_sh = false, saw_nl = false, no_nb_leak = true;
        double t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            std::string tmp;
            if (client.take_in(tmp, seq))
            {
                got_txt = tmp;
                if (got_txt.find("\"nb\"") != std::string::npos)
                    no_nb_leak = false;
                if (got_txt.find("#SH:fire1") != std::string::npos)
                    saw_sh = true;
                if (got_txt.find("#NN:p1;") != std::string::npos && got_txt.find("Bandit_T5_") != std::string::npos)
                    saw_p1 = true;
                if (got_txt.find("#NL:") != std::string::npos && got_txt.find("Suit_") != std::string::npos)
                    saw_nl = true;
                if (saw_p1 && saw_sh && saw_nl)
                    break;
            }
            Sleep(5);
        }
        Stats hst = host.stats();
        std::printf(
            "  [T5a] saw_p1=%d saw_sh=%d saw_nl=%d no_nb=%d npcb=%llu str=%llu frag=%llu hdr_max=%llu p0=%llu\n",
            (int)saw_p1, (int)saw_sh, (int)saw_nl, (int)no_nb_leak, (unsigned long long)hst.dg_n[proto::T_NPCB],
            (unsigned long long)hst.dg_n[proto::T_STR], (unsigned long long)hst.frag_tx_msg,
            (unsigned long long)hst.dg_max[proto::T_HDR], (unsigned long long)hst.p0_tx);
        check(saw_p1 && saw_sh && saw_nl && no_nb_leak,
              "T5a: netbin=1 live UDP delivers reconstructed #NN:p1 + #NL + #SH with zero nb leak");
        check(hst.dg_n[proto::T_NPCB] >= 1 && hst.dg_n[proto::T_STR] >= 1 && hst.frag_tx_msg == 0 &&
                  hst.dg_max[proto::T_HDR] <= proto::MTU_SAFE && hst.p0_tx >= 1,
              "T5a: netbin=1 keeps T_HDR unfragmented on P0 and emits T_NPCB + T_STR");

        // T5a-bundle (#7): Small T_HDR + T_NPCB (<= 1150 B combined) pack into a single T_BUNDLE datagram
        {
            uint64_t b0 = hst.dg_n[proto::T_BUNDLE];
            uint64_t s0 = hst.tot_sent;
            std::string small_x1 = "#H:host,v37,b205,Medium,hst1#SH:bnd1#NN:t555010;r12000;h4;"
                                   "1001,1,50001,250,150,0,40,50,-20,1,9000,1234abcd,2,1,5,1,0,0,0,0,Bandit_T5_1";
            send_host_frame(2, 2.5, small_x1);
            bool saw_bnd = false;
            t0 = clock_s();
            while (clock_s() - t0 < 2.0)
            {
                std::string tmp;
                if (client.take_in(tmp, seq))
                {
                    if (tmp.find("#SH:bnd1") != std::string::npos && tmp.find("#NN:p1;") != std::string::npos)
                    {
                        saw_bnd = true;
                        break;
                    }
                }
                Sleep(5);
            }
            Stats hst2 = host.stats();
            check(saw_bnd && hst2.dg_n[proto::T_BUNDLE] > b0 && (hst2.tot_sent - s0) == 1,
                  "T5a-bundle (#7): T_HDR + T_NPCB <= 1150 B pack into 1 T_BUNDLE datagram");
        }

        // T5b: Live rollback to netbin=0 -> ASCII NN parity with no p1 marker
        host.set_netbin(false);
        Sleep(20);
        std::string ascii_x1 = "#H:host,v37,b205,Medium,hst1#NN:t555099;r12000;h4;"
                               "2001,1,99901,100,200,0,90,0,0,1,10000,abcd1234,2,0,0,0,0,0,0,0,Legacy_Npc";
        send_host_frame(3, 3.0, ascii_x1);
        bool saw_legacy = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            std::string tmp;
            if (client.take_in(tmp, seq))
            {
                if (tmp.find("#NN:t555099;") != std::string::npos && tmp.find("Legacy_Npc") != std::string::npos &&
                    tmp.find("#NN:p1;") == std::string::npos)
                {
                    saw_legacy = true;
                    break;
                }
            }
            Sleep(5);
        }
        check(saw_legacy, "T5b: live rollback netbin=0 restores exact legacy ASCII #NN: parity");

        // T5c (#3): Live toggle netbin 1 -> 0 -> 1 must NOT lock out T_NPCB!
        host.set_netbin(true);
        Sleep(25);
        std::string re_x1 = "#H:host,v37,b205,Medium,hst1#SH:rebin#NN:t555200;r12000;h4;"
                            "2002,1,99902,300,400,0,180,10,0,1,9500,abcd1234,2,0,0,0,0,0,0,0,Reenabled_Npc";
        send_host_frame(4, 4.0, re_x1);
        bool saw_reenabled = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            std::string tmp;
            if (client.take_in(tmp, seq))
            {
                if (tmp.find("#NN:p1;") != std::string::npos && tmp.find("Reenabled_Npc") != std::string::npos)
                {
                    saw_reenabled = true;
                    break;
                }
            }
            Sleep(5);
        }
        check(saw_reenabled, "T5c: live netbin 1->0->1 resumes binary #NN:p1 delivery with zero lockout");

        // T5d (#1): T_HDR arriving between T_NPCB and game-thread take_in() MUST NOT overwrite/lose unread #NN:/#NL:!
        // Drain any pending messages first.
        {
            std::string drain;
            while (client.take_in(drain, seq))
            {
            }
        }
        std::string f4_x1 = "#H:host,v37,b205,Medium,hst1#SH:f4_bin#NN:t555300;r12000;h4;"
                            "3001,1,99903,500,600,0,45,0,0,1,8888,11223344,2,0,0,70001,131079,0,0,0,Survive_Npc;"
                            "b3001,77,10,500,600,150,100,1,600,700,150#NL:3001=Look:/Game/T5d_Suit";
        send_host_frame(5, 5.0, f4_x1);
        // Wait for Client network thread to receive & render Frame 5 WITHOUT calling client.take_in()!
        Sleep(50);
        // Send a second T_NPCB frame (NPC 3002) BEFORE take_in() to verify multi-packet BinDeltaBatch coalescing!
        std::string f5b_x1 = "#H:host,v37,b205,Medium,hst1#SH:f5b_bin#NN:t555305;r12000;h4;"
                             "3001,1,99903,500,600,0,45,0,0,1,8888,11223344,2,0,0,70001,131079,0,0,0,Survive_Npc;"
                             "3002,1,99904,700,800,0,90,0,0,1,7777,11223344,2,0,0,70002,131079,0,0,0,Coalesce_Npc"
                             "#NL:3001=Look:/Game/T5d_Suit";
        send_host_frame(6, 5.02, f5b_x1);
        Sleep(50);
        // Now send Frame 7 (T_HDR only, NO #NN:/#NL:) BEFORE game thread calls client.take_in()!
        send_host_frame(7, 5.05, "#H:host,v37,b205,Medium,hst1#SH:hdr_only_f5");
        // Wait for Client network thread to receive Frame 7 T_HDR and update in_text!
        Sleep(50);

        bool got_merged_f5 = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            std::string tmp;
            if (client.take_in(tmp, seq))
            {
                if (tmp.find("#SH:hdr_only_f5") != std::string::npos && tmp.find("#NN:p1;") != std::string::npos &&
                    tmp.find("Survive_Npc") != std::string::npos && tmp.find("Coalesce_Npc") != std::string::npos &&
                    tmp.find(";b3001,77,") != std::string::npos &&
                    tmp.find("#NL:3001=Look:/Game/T5d_Suit") != std::string::npos)
                {
                    got_merged_f5 = true;
                    break;
                }
            }
            Sleep(5);
        }
        check(got_merged_f5, "T5d: unread T_NPCB #NN:/#NL: (multi-packet NPC+bullet+look) survives subsequent T_HDR "
                             "overwrite until take_in()");

        // Send Frame 8 (T_HDR only): already-consumed deltas MUST NOT re-emit!
        send_host_frame(8, 5.10, "#H:host,v37,b205,Medium,hst1#SH:hdr_only_f6");
        bool got_clean_f6 = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            std::string tmp;
            if (client.take_in(tmp, seq))
            {
                if (tmp.find("#SH:hdr_only_f6") != std::string::npos)
                {
                    got_clean_f6 =
                        (tmp.find(";b3001,77,") == std::string::npos && tmp.find("T5d_Suit") == std::string::npos &&
                         tmp.find("#NN:p1;") == std::string::npos);
                    break;
                }
            }
            Sleep(5);
        }
        check(got_clean_f6, "T5d: consumed T_NPCB #NN:/#NL: deltas do NOT re-emit on subsequent T_HDR");

        host.stop();
        client.stop();
    }
    // T6 (#4): Verify data/mc_tags.tsv relays #WP: (PDA waypoints) in Hub mode.
    {
        std::string tsv;
        for (const char *cand : {"data/mc_tags.tsv", "../../data/mc_tags.tsv", "../../../data/mc_tags.tsv"})
        {
            if (fs::exists(cand))
            {
                tsv = get(cand);
                break;
            }
        }
        auto rtags = relay_tags_d1(tsv);
        check(!tsv.empty() && rtags.count("WP") == 1, "T6: data/mc_tags.tsv enables Hub relay=1 for #WP: waypoints");
    }
    // T7 (#3a): SaveXfer wp_cache hash negotiation over UDP (0-B .sav hit + mismatch full fallback + Hub)
    {
        auto clock_s = [] { return double(GetTickCount64()) / 1000.0; };
        auto pick_port = []() -> int {
            WSADATA wd{};
            WSAStartup(MAKEWORD(2, 2), &wd);
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };

        fs::path t7h = d / "t7_h", t7c = d / "t7_c";
        fs::create_directories(t7h);
        fs::create_directories(t7c);
        const int hport = pick_port(), cport = pick_port();

        // Write valid wp_cache.sav + wp_cache.txt on client
        std::string fake_sav(65536, 'Z');
        for (size_t i = 0; i < fake_sav.size(); ++i)
            fake_sav[i] = (char)('A' + (i % 26));
        put(t7c / "wp_cache.sav", fake_sav);
        const std::string c_hash = "0123456789abcdef";
        const std::string c_sha(64, 'a');
        put(t7c / "wp_cache.txt",
            "#S2WPC 1 guid=TESTGUID kh=1 hs=1 cid=- size=65536 hash=" + c_hash + " sha256=" + c_sha + "\n");

        Config hc;
        hc.role = "host";
        hc.listen = hport;
        hc.peer_host = "127.0.0.1";
        hc.peer_port = cport;
        hc.dir = t7h.wstring();
        hc.loop_ms = 5;
        hc.local_only = true;
        Config cc = hc;
        cc.role = "client";
        cc.listen = cport;
        cc.peer_port = hport;
        cc.dir = t7c.wstring();

        Net host, client;
        check(host.start(hc, [](const std::string &) {}) && client.start(cc, [](const std::string &) {}),
              "T7: host and client started for SaveXfer hash negotiation");

        // Cache-hit transfer (990001)
        put(t7c / "sx_want.txt", "990001\n");
        std::string req_got;
        double t0 = clock_s();
        while (clock_s() - t0 < 3.0)
        {
            if (fs::exists(t7h / "sx_req.txt"))
            {
                req_got = get(t7h / "sx_req.txt");
                if (req_got.find("990001") != std::string::npos)
                    break;
            }
            Sleep(5);
        }
        check(req_got.find("990001 hash=" + c_hash + " size=65536 sha256=" + c_sha) != std::string::npos,
              "T7a: Client wp_cache.txt/sav -> Host sx_req.txt carries hash/size/sha256");

        std::string tiny_hit = "#S2WP_PKG 1 id=990001 hit=1 hash=" + c_hash + " size=65536 sha256=" + c_sha + "\n";
        put(t7h / "sx_out.pkg", tiny_hit);
        t0 = clock_s();
        bool done_hit = false;
        while (clock_s() - t0 < 3.0)
        {
            if (fs::exists(t7c / "sx_in.prog") && get(t7c / "sx_in.prog").find("990001 ") != std::string::npos &&
                get(t7c / "sx_in.prog").find("done") != std::string::npos)
            {
                done_hit = true;
                break;
            }
            Sleep(5);
        }
        Stats hst_after_hit = host.stats();
        check(done_hit && fs::exists(t7c / "sx_in.pkg") && get(t7c / "sx_in.pkg") == tiny_hit &&
                  hst_after_hit.dg_n[proto::T_SXC] <= 2,
              "T7a: Cache hit transfers tiny hit=1 package (0-B .sav wire transfer)");

        // Hash mismatch fallback (990002): Host ignores hit and serves full 65 KB package
        std::string full_pkg = "#S2WP_PKG 1 id=990002 size=65536\n" + fake_sav;
        put(t7c / "sx_want.txt", "990002\n");
        t0 = clock_s();
        while (clock_s() - t0 < 3.0)
        {
            if (fs::exists(t7h / "sx_req.txt") && get(t7h / "sx_req.txt").find("990002") != std::string::npos)
                break;
            Sleep(5);
        }
        put(t7h / "sx_out.pkg", full_pkg);
        t0 = clock_s();
        bool done_miss = false;
        while (clock_s() - t0 < 3.0)
        {
            if (fs::exists(t7c / "sx_in.prog") && get(t7c / "sx_in.prog").find("990002 ") != std::string::npos &&
                get(t7c / "sx_in.prog").find("done") != std::string::npos)
            {
                done_miss = true;
                break;
            }
            Sleep(5);
        }
        check(done_miss && get(t7c / "sx_in.pkg") == full_pkg,
              "T7b: Cache miss falls back to full 65 KB package transfer cleanly");

        host.stop();
        client.stop();

        // Hub SaveXfer hash forwarding check (T7c)
        fs::path th = d / "t7_hub", tc = d / "t7_hubc";
        fs::create_directories(th);
        fs::create_directories(tc);
        put(tc / "wp_cache.sav", fake_sav);
        put(tc / "wp_cache.txt",
            "#S2WPC 1 guid=HUBG kh=1 hs=1 cid=- size=65536 hash=" + c_hash + " sha256=" + c_sha + "\n");
        const int hubp = pick_port(), cp2 = pick_port();
        Config hubc;
        hubc.role = "host";
        hubc.listen = hubp;
        hubc.peer_host = "127.0.0.1";
        hubc.peer_port = cp2;
        hubc.maxclients = 4;
        hubc.dir = th.wstring();
        hubc.loop_ms = 5;
        hubc.local_only = true;
        Config hubcli = hubc;
        hubcli.role = "client";
        hubcli.listen = cp2;
        hubcli.maxclients = 1;
        hubcli.peer_host = "127.0.0.1";
        hubcli.peer_port = hubp;
        hubcli.dir = tc.wstring();
        Net hnet, cnet;
        check(hnet.start(hubc, [](const std::string &) {}) && cnet.start(hubcli, [](const std::string &) {}),
              "T7c: Hub and client started");
        {
            js::V doc = js::V::Object();
            doc.set("v", js::V::Int(proto::PROTO));
            doc.set("sid", js::V::Str("t7-hubc"));
            doc.set("f", js::V::Int(1));
            doc.set("t", js::V::Real(1.0));
            doc.set("x", js::V::Real(0.0));
            doc.set("y", js::V::Real(0.0));
            doc.set("z", js::V::Real(0.0));
            doc.set("x1", js::V::Str("#H:hubc,v37,b205,Medium,hc"));
            doc.set("need", js::V::Str(""));
            doc.set("apps", js::V::Arr());
            doc.set("npcs", js::V::Arr());
            cnet.put_out(js::dumps(doc, true));
            double tw = clock_s();
            while (hnet.stats().conns < 1 && clock_s() - tw < 2.0)
                Sleep(5);
        }
        put(tc / "sx_want.txt", "990003\n");
        std::string hreq;
        t0 = clock_s();
        while (clock_s() - t0 < 3.0)
        {
            if (fs::exists(th / "sx_req.txt"))
            {
                hreq = get(th / "sx_req.txt");
                if (hreq.find("990003") != std::string::npos)
                    break;
            }
            Sleep(5);
        }
        check(hreq.find("990003 hash=" + c_hash + " size=65536 sha256=" + c_sha) != std::string::npos,
              "T7c: Hub sx_req.txt also receives validated hash/size/sha256");
        hnet.stop();
        cnet.stop();
    }
    // T8 (#5A): S2BIN1 trailer encode-once slice-memcpy path over Hub (mixed netbin=1 & netbin=0 views)
    {
        auto clock_s = [] { return double(GetTickCount64()) / 1000.0; };
        auto pick_port = []() -> int {
            WSADATA wd{};
            WSAStartup(MAKEWORD(2, 2), &wd);
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };

        fs::path hd = d / "t8_h", c0d = d / "t8_c0", c1d = d / "t8_c1";
        fs::create_directories(hd);
        fs::create_directories(c0d);
        fs::create_directories(c1d);
        const int hp = pick_port(), p0 = pick_port(), p1 = pick_port();

        Config hc;
        hc.role = "host";
        hc.listen = hp;
        hc.peer_host = "127.0.0.1";
        hc.peer_port = p0;
        hc.maxclients = 4;
        hc.dir = hd.wstring();
        hc.loop_ms = 5;
        hc.local_only = true;
        hc.netbin = true;

        Config cc0 = hc;
        cc0.role = "client";
        cc0.maxclients = 1;
        cc0.peer_host = "127.0.0.1";
        cc0.peer_port = hp;
        cc0.listen = p0;
        cc0.dir = c0d.wstring();
        cc0.netbin = true;

        Config cc1 = cc0;
        cc1.listen = p1;
        cc1.dir = c1d.wstring();
        cc1.netbin = false; // legacy fallback view simultaneously!

        Net host, c0, c1;
        check(host.start(hc, [](const std::string &) {}) && c0.start(cc0, [](const std::string &) {}) &&
                  c1.start(cc1, [](const std::string &) {}),
              "T8: Hub and 2 clients (netbin=1 & netbin=0) started");

        auto hello_cli = [](Net &n, const char *sid, const char *tag) {
            js::V doc = js::V::Object();
            doc.set("v", js::V::Int(proto::PROTO));
            doc.set("sid", js::V::Str(sid));
            doc.set("f", js::V::Int(1));
            doc.set("t", js::V::Real(1.0));
            doc.set("x", js::V::Real(0.0));
            doc.set("y", js::V::Real(0.0));
            doc.set("z", js::V::Real(0.0));
            doc.set("x1", js::V::Str(tag));
            doc.set("need", js::V::Str(""));
            doc.set("apps", js::V::Arr());
            doc.set("npcs", js::V::Arr());
            n.put_out(js::dumps(doc, true));
        };
        hello_cli(c0, "t8-c0", "#H:c0,v37,b205,Medium,c0");
        {
            double tw = clock_s();
            while (host.stats().conns < 1 && clock_s() - tw < 2.0)
                Sleep(5);
        }
        hello_cli(c1, "t8-c1", "#H:c1,v37,b205,Medium,c1");
        {
            double tw = clock_s();
            while (host.stats().conns < 2 && clock_s() - tw < 2.0)
                Sleep(5);
        }
        Sleep(20);

        // Build S2BIN1 snapshot (4001 view 0 only, 4002 views 0 & 1)
        bin::NpcSnapshot snap;
        snap.host_ms = 777001;
        snap.has_radius = true;
        snap.host_r = 12000.0;
        snap.hp_scale = 10000;
        {
            bin::NpcState n1;
            n1.uid = 4001;
            n1.pid = 1;
            n1.nm = "70001";
            n1.x = 300;
            n1.y = 400;
            n1.zg = 0;
            n1.fl = bin::kFlAlive;
            n1.hp = 9000;
            n1.lk = 0x11223344u;
            n1.ext = true;
            n1.sid = "BinTrailer_V0Only";
            n1.view_mask = 0x01u;
            snap.npcs.push_back(n1);
        }
        {
            bin::NpcState n2;
            n2.uid = 4002;
            n2.pid = 1;
            n2.nm = "70002";
            n2.x = 600;
            n2.y = 800;
            n2.zg = 0;
            n2.fl = bin::kFlAlive;
            n2.hp = 8500;
            n2.lk = 0x55667788u;
            n2.ext = true;
            n2.sid = "BinTrailer_Shared";
            n2.view_mask = 0x03u;
            snap.npcs.push_back(n2);
        }
        snap.looks.push_back({4002, "Suit:/Game/SharedSuit", 0x03u});
        std::string bin_blob = bin::serialize_snapshot(snap);

        js::V hdoc = js::V::Object();
        hdoc.set("v", js::V::Int(proto::PROTO));
        hdoc.set("sid", js::V::Str("t8-host"));
        hdoc.set("f", js::V::Int(2));
        hdoc.set("t", js::V::Real(2.0));
        hdoc.set("x", js::V::Real(0.0));
        hdoc.set("y", js::V::Real(0.0));
        hdoc.set("z", js::V::Real(0.0));
        hdoc.set("x1", js::V::Str("#H:host,v37,b205,Medium,h8#SH:t8_ok"));
        hdoc.set("need", js::V::Str(""));
        hdoc.set("apps", js::V::Arr());
        hdoc.set("npcs", js::V::Arr());
        std::string wire_msg = js::dumps(hdoc, true);
        const uint32_t blen = (uint32_t)bin_blob.size();
        const uint8_t hdr[11] = {0,
                                 'S',
                                 '2',
                                 'B',
                                 'I',
                                 'N',
                                 '1',
                                 (uint8_t)(blen & 0xffu),
                                 (uint8_t)((blen >> 8) & 0xffu),
                                 (uint8_t)((blen >> 16) & 0xffu),
                                 (uint8_t)((blen >> 24) & 0xffu)};
        wire_msg.append(reinterpret_cast<const char *>(hdr), sizeof(hdr));
        wire_msg.append(bin_blob);
        host.put_out(wire_msg);

        uint64_t seq0 = 0, seq1 = 0;
        bool c0_ok = false, c1_ok = false;
        double t0 = clock_s();
        while (clock_s() - t0 < 3.0)
        {
            std::string t;
            if (c0.take_in(t, seq0))
            {
                if (t.find("#SH:t8_ok") != std::string::npos && t.find("#NN:p1;") != std::string::npos &&
                    t.find("BinTrailer_V0Only") != std::string::npos &&
                    t.find("BinTrailer_Shared") != std::string::npos)
                    c0_ok = true;
            }
            if (c1.take_in(t, seq1))
            {
                if (t.find("#SH:t8_ok") != std::string::npos && t.find("#NN:t777001;") != std::string::npos &&
                    t.find("BinTrailer_Shared") != std::string::npos &&
                    t.find("BinTrailer_V0Only") == std::string::npos &&
                    t.find("#NL:4002=Suit:/Game/SharedSuit") != std::string::npos)
                    c1_ok = true;
            }
            if (c0_ok && c1_ok)
                break;
            Sleep(5);
        }
        Stats hst8 = host.stats();
        check(c0_ok && hst8.dg_n[proto::T_NPCB] >= 1,
              "T8a: S2BIN1 trailer delivers Hub netbin=1 slice-memcpy T_NPCB per view_mask");
        check(c1_ok, "T8b: Hub simultaneously renders legacy #NN:/#NL: fallback for netbin=0 client");

        host.stop();
        c0.stop();
        c1.stop();
    }
    // T9: Audit 4 #1 (Net::peek_in non-destructive), Audit 4 #5 (Hub NAT move peer_netbin transition),
    //     Audit 3 #1 (tot_recv advances on T_SXI wp_cache hit)
    {
        auto clock_s = [] { return double(GetTickCount64()) / 1000.0; };
        auto pick_port = []() -> int {
            WSADATA wd{};
            WSAStartup(MAKEWORD(2, 2), &wd);
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };

        // T9a: Net::peek_in does not touch take_in seq or drain vin_bin[0]
        fs::path hd = d / "t9_h", cd = d / "t9_c";
        fs::create_directories(hd);
        fs::create_directories(cd);
        const int hp = pick_port(), cp = pick_port();
        Config hc;
        hc.role = "host";
        hc.listen = hp;
        hc.peer_host = "127.0.0.1";
        hc.peer_port = cp;
        hc.maxclients = 1;
        hc.dir = hd.wstring();
        hc.loop_ms = 5;
        hc.local_only = true;
        hc.netbin = true;
        Config cc = hc;
        cc.role = "client";
        cc.listen = cp;
        cc.peer_port = hp;
        cc.dir = cd.wstring();
        Net host, cli;
        check(host.start(hc, [](const std::string &) {}) && cli.start(cc, [](const std::string &) {}),
              "T9a: 1v1 host & client started");

        auto send_hello = [](Net &n, const char *sid, int64_t f) {
            js::V doc = js::V::Object();
            doc.set("v", js::V::Int(proto::PROTO));
            doc.set("sid", js::V::Str(sid));
            doc.set("f", js::V::Int(f));
            doc.set("t", js::V::Real((double)f));
            doc.set("x", js::V::Real(0.0));
            doc.set("y", js::V::Real(0.0));
            doc.set("z", js::V::Real(0.0));
            doc.set("x1", js::V::Str("#H:p,v37,b205,Medium,p"));
            doc.set("need", js::V::Str(""));
            doc.set("apps", js::V::Arr());
            doc.set("npcs", js::V::Arr());
            n.put_out(js::dumps(doc, true));
        };
        send_hello(cli, "t9-cli", 1);
        for (int ms = 0; ms < 500 && host.stats().tot_recv < 1; ms += 5)
            Sleep(5);

        bin::NpcSnapshot snap;
        snap.host_ms = 888001;
        snap.has_radius = true;
        snap.host_r = 12000.0;
        snap.hp_scale = 10000;
        bin::NpcState n1;
        n1.uid = 5001;
        n1.pid = 1;
        n1.nm = "80001";
        n1.x = 100;
        n1.y = 200;
        n1.zg = 0;
        n1.fl = bin::kFlAlive;
        n1.hp = 9000;
        n1.ext = true;
        n1.sid = "PeekIn_TestNpc";
        snap.npcs.push_back(n1);
        std::string bin_blob = bin::serialize_snapshot(snap);

        js::V hdoc = js::V::Object();
        hdoc.set("v", js::V::Int(proto::PROTO));
        hdoc.set("sid", js::V::Str("t9-host"));
        hdoc.set("f", js::V::Int(2));
        hdoc.set("t", js::V::Real(2.0));
        hdoc.set("x", js::V::Real(0.0));
        hdoc.set("y", js::V::Real(0.0));
        hdoc.set("z", js::V::Real(0.0));
        hdoc.set("x1", js::V::Str("#H:host,v37,b205,Medium,h9"));
        hdoc.set("need", js::V::Str(""));
        hdoc.set("apps", js::V::Arr());
        hdoc.set("npcs", js::V::Arr());
        std::string wire_msg = js::dumps(hdoc, true);
        const uint32_t blen = (uint32_t)bin_blob.size();
        const uint8_t hdr[11] = {0,
                                 'S',
                                 '2',
                                 'B',
                                 'I',
                                 'N',
                                 '1',
                                 (uint8_t)(blen & 0xffu),
                                 (uint8_t)((blen >> 8) & 0xffu),
                                 (uint8_t)((blen >> 16) & 0xffu),
                                 (uint8_t)((blen >> 24) & 0xffu)};
        wire_msg.append(reinterpret_cast<const char *>(hdr), sizeof(hdr));
        wire_msg.append(bin_blob);
        host.put_out(wire_msg);

        uint64_t peek_seq = 0, take_seq = 0;
        std::string peeked, taken;
        double t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            if (cli.peek_in(peeked, peek_seq) && peeked.find("PeekIn_TestNpc") != std::string::npos)
                break;
            Sleep(5);
        }
        check(peek_seq > 0 && peeked.find("#NN:p1;") != std::string::npos &&
                  peeked.find("PeekIn_TestNpc") != std::string::npos,
              "T9a: Net::peek_in sees spliced #NN: bin frame");
        check(take_seq == 0 && cli.take_in(taken, take_seq) && taken.find("#NN:p1;") != std::string::npos &&
                  taken.find("PeekIn_TestNpc") != std::string::npos,
              "T9a: Net::take_in still receives full spliced #NN: frame after peek_in");

        // T9c: T_SXI wp_cache hit advances tot_recv
        const std::string c_hash = "0123456789abcdef";
        const std::string c_sha(64, 'a');
        const std::string fake_sav(4096, 'Z');
        const std::string tiny_hit = "#S2WP_PKG 1 id=990004 hit=1 hash=" + c_hash + " size=4096 sha256=" + c_sha + "\n";
        put(hd / "sx_out.pkg", tiny_hit);
        put(cd / "wp_cache.sav", fake_sav);
        put(cd / "wp_cache.txt",
            "#S2WPC 1 guid=T9G kh=1 hs=1 cid=- size=4096 hash=" + c_hash + " sha256=" + c_sha + "\n");
        const uint64_t rx_before = cli.stats().tot_recv;
        put(cd / "sx_want.txt", "990004\n");
        bool sxi_done = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            if (fs::exists(cd / "sx_in.prog") && get(cd / "sx_in.prog").find("990004 ") != std::string::npos &&
                get(cd / "sx_in.prog").find("done") != std::string::npos)
            {
                sxi_done = true;
                break;
            }
            Sleep(5);
        }
        check(sxi_done && cli.stats().tot_recv > rx_before, "T9c: T_SXI wp_cache hit advances tot_recv");
        host.stop();
        cli.stop();

        // T9b: Hub NAT move transitioning netbin 0 -> 1 resets bin_enc and delivers binary T_NPCB
        fs::path mhd = d / "t9b_h", mcd = d / "t9b_c";
        fs::create_directories(mhd);
        fs::create_directories(mcd);
        const int mhp = pick_port(), mcp1 = pick_port(), mcp2 = pick_port();
        Config mhc;
        mhc.role = "host";
        mhc.listen = mhp;
        mhc.peer_host = "127.0.0.1";
        mhc.peer_port = mcp1;
        mhc.maxclients = 4;
        mhc.dir = mhd.wstring();
        mhc.loop_ms = 5;
        mhc.local_only = true;
        mhc.netbin = true;
        Net mhub;
        check(mhub.start(mhc, [](const std::string &) {}), "T9b: Hub started");

        // Phase 1: client connects on mcp1 with netbin=0
        Config mcc1 = mhc;
        mcc1.role = "client";
        mcc1.maxclients = 1;
        mcc1.listen = mcp1;
        mcc1.peer_port = mhp;
        mcc1.dir = mcd.wstring();
        mcc1.netbin = false;
        {
            Net mc1;
            check(mc1.start(mcc1, [](const std::string &) {}), "T9b: Client phase 1 (netbin=0) started");
            send_hello(mc1, "t9b-cli", 1);
            double tw = clock_s();
            while (mhub.stats().conns < 1 && clock_s() - tw < 2.0)
                Sleep(5);
            mc1.stop();
        }

        // Phase 2: same sid moves to mcp2 with netbin=1 (without waiting for hub slot expiry)
        Config mcc2 = mcc1;
        mcc2.listen = mcp2;
        mcc2.netbin = true;
        Net mc2;
        check(mc2.start(mcc2, [](const std::string &) {}), "T9b: Client phase 2 (move, netbin=1) started");
        const uint64_t mhub_rx_before = mhub.stats().tot_recv;
        send_hello(mc2, "t9b-cli", 2);
        for (int ms = 0; ms < 500 && mhub.stats().tot_recv <= mhub_rx_before; ms += 5)
            Sleep(5);
        mhub.put_out(wire_msg);
        uint64_t mseq = 0;
        std::string mgot;
        bool move_ok = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            if (mc2.take_in(mgot, mseq) && mgot.find("#NN:p1;") != std::string::npos &&
                mgot.find("PeekIn_TestNpc") != std::string::npos)
            {
                move_ok = true;
                break;
            }
            Sleep(5);
        }
        check(move_ok, "T9b: Hub NAT move 0->1 transitions peer_netbin and delivers T_NPCB");
        mc2.stop();
        mhub.stop();

        // T10 (R7.1): Hub::want holds sx_req.txt when hub->world is loading (1) or held (2), and queues once up (3)
        fs::path r7h = d / "r7_hub", r7c = d / "r7_cli";
        fs::create_directories(r7h);
        fs::create_directories(r7c);
        const int r7hp = pick_port(), r7cp = pick_port();
        Config r7hc;
        r7hc.role = "host";
        r7hc.listen = r7hp;
        r7hc.peer_host = "127.0.0.1";
        r7hc.peer_port = r7cp;
        r7hc.maxclients = 4;
        r7hc.dir = r7h.wstring();
        r7hc.loop_ms = 5;
        r7hc.local_only = true;
        Config r7cc = r7hc;
        r7cc.role = "client";
        r7cc.maxclients = 1;
        r7cc.listen = r7cp;
        r7cc.peer_port = r7hp;
        r7cc.dir = r7c.wstring();
        Net r7hub, r7cli;
        check(r7hub.start(r7hc, [](const std::string &) {}) && r7cli.start(r7cc, [](const std::string &) {}),
              "T10: Hub and client started for R7.1 Hub::want gate");
        r7hub.put_world("0,1");
        send_hello(r7cli, "r7-cli", 1);
        t0 = clock_s();
        while (clock_s() - t0 < 2.0 && r7cli.roster().you < 1)
            Sleep(5);
        check(r7cli.roster().you >= 1, "T10: Client admitted to Hub");
        put(r7c / "sx_want.txt", "91792417739901\n");
        Sleep(150);
        check(!fs::exists(r7h / "sx_req.txt"), "T10: Hub::want does NOT queue sx_req.txt while world=0,1 (loading)");
        r7hub.put_world("0,2");
        Sleep(150);
        check(!fs::exists(r7h / "sx_req.txt"), "T10: Hub::want does NOT queue sx_req.txt while world=0,2 (held)");
        r7hub.put_world("1,3");
        t0 = clock_s();
        while (clock_s() - t0 < 2.0 && !fs::exists(r7h / "sx_req.txt"))
            Sleep(5);
        check(fs::exists(r7h / "sx_req.txt") && get(r7h / "sx_req.txt").rfind("91792417739901", 0) == 0,
              "T10: Hub::want queues sx_req.txt once world transitions to 1,3 (up)");
        r7cli.stop();
        r7hub.stop();

        // T11: WireVersion T_HELLO, T_PING last_rx_age, T_DISCR wire, and kLaneP1 non-QL T_APP
        {
            disc::Info di;
            di.name = "H";
            di.id = "S1";
            di.port = 7779;
            di.wire = "DEADBEEF01234567";
            int64_t dn = 0;
            disc::Host dh;
            check(disc::parse_reply(disc::reply(di, 99), dh, dn) && dn == 99 && dh.wire == "DEADBEEF01234567",
                  "T11a: T_DISCR round-trips wire field");

            js::V doc = js::V::Object();
            doc.set("v", js::V::Int(proto::PROTO));
            doc.set("sid", js::V::Str("S1"));
            doc.set("f", js::V::Int(1));
            doc.set("t", js::V::Real(1.0));
            doc.set("x", js::V::Real(0));
            doc.set("y", js::V::Real(0));
            doc.set("z", js::V::Real(0));
            doc.set("yaw", js::V::Real(0));
            doc.set("pt", js::V::Real(0));
            doc.set("x1", js::V::Str("#H:host,v37-b53,b205,Medium,AAA"));
            doc.set("need", js::V::Str(""));
            doc.set("npcs", js::V::Arr());
            js::V apps = js::V::Arr();
            js::V a_eq = js::V::Object();
            a_eq.set("a", js::V::Str("eq1"));
            a_eq.set("mesh", js::V::Str("AK74"));
            js::V a_ql = js::V::Object();
            a_ql.set("a", js::V::Str("ql1"));
            a_ql.set("mesh", js::V::Str("@x"));
            apps.a.push_back(a_eq);
            apps.a.push_back(a_ql);
            doc.set("apps", apps);
            proto::Sender lsnd;
            proto::AppCache lac;
            std::vector<const proto::AppCache *> lhaves{&lac};
            std::vector<std::string> lcom, lhdrs;
            std::string lmsg;
            auto lerr = lsnd.split_n(js::dumps(doc, true), 10.0, lhaves, lcom, lhdrs, lmsg);
            check(lerr == proto::Sender::Err::none && lsnd.common_lanes().size() == 2 &&
                      lsnd.common_lanes()[0] == bin::kLaneP1 && lsnd.common_lanes()[1] == bin::kLaneP2,
                  "T11b: non-QL T_APP routes to kLaneP1 while QL @x routes to kLaneP2");

            // Cold wire_ver mismatch rejects without Hub admission
            fs::path wh = d / "w_hub", wc = d / "w_cli";
            fs::create_directories(wh);
            fs::create_directories(wc);
            const int whp = pick_port(), wcp = pick_port();
            Config whc;
            whc.role = "host";
            whc.listen = whp;
            whc.peer_host = "127.0.0.1";
            whc.peer_port = wcp;
            whc.maxclients = 4;
            whc.dir = wh.wstring();
            whc.loop_ms = 5;
            whc.local_only = true;
            whc.wire_ver = "AAAA1111BBBB2222";
            whc.wire_chk = 1;
            Config wcc = whc;
            wcc.role = "client";
            wcc.maxclients = 1;
            wcc.listen = wcp;
            wcc.peer_port = whp;
            wcc.dir = wc.wstring();
            wcc.wire_ver = "CCCC3333DDDD4444";
            Net whub, wcli;
            check(whub.start(whc, [](const std::string &) {}) && wcli.start(wcc, [](const std::string &) {}),
                  "T11c: Hub + cold mismatched client started");
            send_hello(wcli, "w-bad", 1);
            t0 = clock_s();
            while (clock_s() - t0 < 2.0 && !wcli.stats().wire_mismatch)
                Sleep(10);
            check(wcli.stats().wire_mismatch && !wcli.stats().wire_retrying && whub.stats().conns == 0,
                  "T11c: cold wire_ver mismatch sets wire_mismatch immediately and blocks Hub::admit");
            wcli.stop();

            // Hot-reload mismatch (hot_epoch > 0) enters 120 s retry window without immediate wire_mismatch
            wcc.hot_epoch = 2;
            wcc.hot_retry = true;
            Net rcli;
            check(rcli.start(wcc, [](const std::string &) {}), "T11d: hot-reloaded mismatched client started");
            t0 = clock_s();
            while (clock_s() - t0 < 2.0 && !rcli.stats().wire_retrying)
                Sleep(10);
            check(rcli.stats().wire_retrying && !rcli.stats().wire_mismatch,
                  "T11d: hot_epoch > 0 mismatch enters wire_retrying window instead of aborting");
            rcli.stop();

            // Matching wire_ver passes handshake, admits Hub client, and T_PING keeps view_last_rx_age fresh
            wcc.wire_ver = whc.wire_ver;
            wcc.hot_epoch = 0;
            wcc.hot_retry = false;
            Net ocli;
            check(ocli.start(wcc, [](const std::string &) {}), "T11e: matching wire_ver client started");
            t0 = clock_s();
            while (clock_s() - t0 < 2.0 && !ocli.stats().wire_hello_ok)
                Sleep(10);
            check(ocli.stats().wire_hello_ok && !ocli.stats().wire_mismatch,
                  "T11e: matching wire_ver completes T_HELLO before any snapshot");
            send_hello(ocli, "w-ok", 1);
            t0 = clock_s();
            while (clock_s() - t0 < 2.0 && ocli.roster().you < 1)
                Sleep(10);
            Sleep(100);
            const Stats ost = ocli.stats();
            const Stats hst = whub.stats();
            check(ocli.roster().you >= 1 && ost.view_last_rx_age[0] >= 0.0 && ost.view_last_rx_age[0] < 3.0 &&
                      hst.view_last_rx_age[0] >= 0.0 && hst.view_last_rx_age[0] < 3.0,
                  "T11e: matching client admitted and view_last_rx_age[0] is fresh");
            ocli.stop();
            whub.stop();

            // T11f: link ids ride T_HELLO as extra keys
            {
                Config lc;
                lc.wire_ver = "AAAA1111BBBB2222";
                lc.hot_epoch = 4;
                lc.link_self = [] {
                    s2r::link::Ident id;
                    id.proc = "1a2c.69a1b2c3";
                    id.log = "ce7639be3e129a10";
                    id.world = "ab12cd34";
                    id.kh = 7;
                    id.up_s = 1200;
                    return id;
                };
                const s2r::link::JoinStamp js2{2, 1};
                HelloMsg rt;
                check(parse_hello(pack_hello(lc, false, 1, &js2), rt) && rt.ok == 1 && rt.epoch == 4 &&
                          rt.wire == "AAAA1111BBBB2222",
                      "T11f: hello with link ids still parses ok/epoch/wire");
                check(rt.link.id.proc == "1a2c.69a1b2c3" && rt.link.id.log == "ce7639be3e129a10" &&
                          rt.link.id.world == "ab12cd34" && rt.link.id.kh == 7 && rt.link.id.up_s == 1200 &&
                          rt.link.id.gen == 4 && rt.link.id.build == "AAAA1111BBBB2222" && rt.link.join.n == 2 &&
                          rt.link.join.rejoin == 1,
                      "T11f: link ids and join count round-trip through pack_hello/parse_hello");

                // A hello from a build without the keys: same fields as before, nothing invented.
                js::V oldh = js::V::Object();
                oldh.set("wire", js::V::Str("AAAA1111BBBB2222"));
                oldh.set("epoch", js::V::Int(3));
                oldh.set("reloading", js::V::Int(0));
                oldh.set("chk", js::V::Int(1));
                oldh.set("ok", js::V::Int(1));
                HelloMsg oh;
                check(parse_hello(proto::pack(proto::T_HELLO, oldh), oh) && oh.ok == 1 && oh.epoch == 3 &&
                          oh.wire == "AAAA1111BBBB2222",
                      "T11f: hello without link keys keeps ok/epoch/wire");
                check(oh.link.id.proc.empty() && oh.link.id.log.empty() && oh.link.id.world.empty() && !oh.link.id.kh &&
                          !oh.link.id.up_s && !oh.link.join.n && !oh.link.join.rejoin,
                      "T11f: hello without link keys leaves the link ids empty");

                // Wrong-typed or hostile values are dropped, not trusted.
                js::V badh = oldh;
                badh.set("proc", js::V::Int(5));
                badh.set("log", js::V::Str("a b\r\nc=\"d"));
                badh.set("kh", js::V::Str("x"));
                badh.set("jn", js::V::Int(-3));
                HelloMsg bh;
                check(parse_hello(proto::pack(proto::T_HELLO, badh), bh) && bh.link.id.proc.empty() &&
                          bh.link.id.log == "abcd" && !bh.link.id.kh && !bh.link.join.n,
                      "T11f: wrong-typed or unsafe link keys are dropped or cleaned");

                // A later hello fills what it carries; a new process id starts a clean record.
                s2r::link::PeerLink pl = rt.link;
                s2r::link::PeerLink later;
                later.id.gen = 5;
                pl.merge(later);
                check(pl.id.proc == "1a2c.69a1b2c3" && pl.id.gen == 5 && pl.join.n == 2,
                      "T11f: merge keeps earlier ids and takes the newer generation");
                s2r::link::PeerLink other;
                other.id.proc = "ffff.1";
                pl.merge(other);
                check(pl.id.proc == "ffff.1" && !pl.join.n && pl.id.log.empty(),
                      "T11f: a different process id resets the merged record");
            }

            // T11g: over real sockets the client learns the host's ids and join count; a second join by the same
            // client process counts 2 and flags the rejoin, and a new host process starts over at 1.
            {
                fs::path gh = d / "g_hub", gc = d / "g_cli";
                fs::create_directories(gh);
                fs::create_directories(gc);
                auto host_cfg = [&](const std::string &proc, const std::string &seed) {
                    Config c = whc;
                    c.listen = pick_port();
                    c.dir = gh.wstring();
                    c.joins_seed = seed;
                    c.link_self = [proc] {
                        s2r::link::Ident id;
                        id.proc = proc;
                        id.log = "hostlog";
                        id.world = "ab12cd34";
                        id.kh = 7;
                        return id;
                    };
                    return c;
                };
                auto cli_cfg = [&](const Config &h, const std::string &proc) {
                    Config c = h;
                    c.role = "client";
                    c.maxclients = 1;
                    c.listen = pick_port();
                    c.peer_port = h.listen;
                    c.dir = gc.wstring();
                    c.link_self = [proc] {
                        s2r::link::Ident id;
                        id.proc = proc;
                        id.log = "clilog";
                        return id;
                    };
                    return c;
                };
                auto join_once = [&](const Config &hc, Net &host, const std::string &cproc, s2r::link::PeerLink &seen) {
                    Config cc = cli_cfg(hc, cproc);
                    Net cli;
                    if (!cli.start(cc, [](const std::string &) {}))
                        return false;
                    double w0 = clock_s();
                    while (clock_s() - w0 < 3.0 && !cli.stats().wire_hello_ok)
                        Sleep(10);
                    send_hello(cli, "g-ok", 1);
                    while (clock_s() - w0 < 3.0 && (cli.roster().you < 1 || !cli.peer_link(0, seen) || !seen.join.n))
                        Sleep(10);
                    cli.peer_link(0, seen);
                    cli.bye(200);
                    cli.stop();
                    w0 = clock_s();
                    while (clock_s() - w0 < 3.0 && host.stats().conns != 0)
                        Sleep(10);
                    return host.stats().conns == 0;
                };
                std::string saved;
                Config hc1 = host_cfg("h1.aa", "");
                hc1.joins_save = [&saved](const std::string &s) { saved = s; };
                Net h1;
                check(h1.start(hc1, [](const std::string &) {}), "T11g: host started");
                s2r::link::PeerLink s1, s2;
                check(join_once(hc1, h1, "c1.bb", s1), "T11g: first client left the host");
                check(s1.id.proc == "h1.aa" && s1.id.log == "hostlog" && s1.id.world == "ab12cd34" && s1.id.kh == 7 &&
                          s1.id.gen == 0 && s1.id.build == "AAAA1111BBBB2222" && s1.join.n == 1 && s1.join.rejoin == 0,
                      "T11g: client learns host ids and join_n=1 rejoin=0 on the first join");
                check(join_once(hc1, h1, "c1.bb", s2) && s2.join.n == 2 && s2.join.rejoin == 1 && s2.id.proc == "h1.aa",
                      "T11g: the same client process joining again gets join_n=2 rejoin=1");
                check(saved == "c1.bb:2", "T11g: join counts are handed to the save hook for a hot reload");
                h1.stop();
                // The same host process after a hot reload (seeded) counts on; a new host process starts at 1.
                Config hc2 = host_cfg("h1.aa", saved);
                Net h2;
                s2r::link::PeerLink s3, s4;
                check(h2.start(hc2, [](const std::string &) {}) && join_once(hc2, h2, "c1.bb", s3) && s3.join.n == 3 &&
                          s3.join.rejoin == 1,
                      "T11g: a host hot reload keeps the join count");
                h2.stop();
                Config hc3 = host_cfg("h2.cc", "");
                Net h3;
                check(h3.start(hc3, [](const std::string &) {}) && join_once(hc3, h3, "c1.bb", s4) &&
                          s4.id.proc == "h2.cc" && s4.join.n == 1 && s4.join.rejoin == 0,
                      "T11g: a new host process starts the same client at join_n=1");
                h3.stop();

                // T11h: a different process answering from the same address ends the old process's join, so the old
                // one coming back counts as a new join and the new one starts at 1.
                {
                    Config hcfg = hc3;
                    hcfg.maxclients = 4;
                    hcfg.dir = (d / "hub_proc_swap").wstring();
                    fs::create_directories(d / "hub_proc_swap");
                    Hub hub(hcfg);
                    hub.send = [](const std::string &, const sockaddr_in &) { return true; };
                    hub.say = [](const std::string &) {};
                    hub.warn = [](const char *, const std::string &) {};
                    hub.view_bye = [](int, const std::string &, bool) {};
                    hub.publish = [](const Roster &) {};
                    Stats hst;
                    uint64_t tot = 0;
                    sockaddr_in a{};
                    a.sin_family = AF_INET;
                    a.sin_port = htons(41101);
                    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                    auto hello_from = [&](const std::string &proc) {
                        Config cc = hcfg;
                        cc.role = "client";
                        cc.link_self = [proc] {
                            s2r::link::Ident id;
                            id.proc = proc;
                            return id;
                        };
                        return pack_hello(cc, false);
                    };
                    hub.rx(hello_from("p1.aa"), a, 10.0, hst, tot);
                    check(hub.gates.begin()->second.peer_link.join.n == 1, "T11h: first process joins as 1");
                    hub.rx(hello_from("p2.bb"), a, 11.0, hst, tot);
                    check(hub.gates.size() == 1 && hub.gates.begin()->second.peer_link.id.proc == "p2.bb" &&
                              hub.gates.begin()->second.peer_link.join.n == 1,
                          "T11h: the process that took the address starts at 1");
                    check(hub.joins.join("p1.aa").n == 2, "T11h: the process it replaced no longer counts as joined");
                }
            }
        }
    }

    // T12: Track 10A time-based LaneScheduler token bucket (256 KB/s, 16 KB burst, 0.5x degraded, P0 unconditional)
    {
        bin::LaneScheduler sched;
        sched.token_bucket = true;
        const std::string p0_2kb(2048, '0');
        const std::string p1_1kb(1024, '1');
        for (int i = 0; i < 2; ++i)
            sched.push(bin::kLaneP0, p0_2kb);
        for (int i = 0; i < 20; ++i)
            sched.push(bin::kLaneP1, p1_1kb);
        std::vector<uint8_t> drained_lanes;
        sched.drain(10.0, sched.default_tick_budget,
                    [&](const std::string &, uint8_t l) { drained_lanes.push_back(l); });
        // 16 KB burst -> 4 KB P0 leaves 12 KB tokens -> 12 x 1 KB P1 drained, 8 x 1 KB P1 left queued
        check(sched.queued(bin::kLaneP0) == 0 && sched.queued(bin::kLaneP1) == 8 && drained_lanes.size() == 14,
              "T12a: LaneScheduler drains P0 unconditionally and throttles P1 at 16 KB burst");
        // Drain tokens completely to 0, then verify P0 still drains unconditionally without going negative
        for (int i = 0; i < 8; ++i)
            sched.push(bin::kLaneP1, p1_1kb);
        sched.drain(10.020, sched.default_tick_budget, [&](const std::string &, uint8_t) {});
        const double tok_before_p0 = sched.available_tokens(10.020);
        sched.push(bin::kLaneP0, std::string(4096, '0'));
        sched.drain(10.020, sched.default_tick_budget, [&](const std::string &, uint8_t) {});
        check(sched.queued(bin::kLaneP0) == 0 && sched.available_tokens(10.020) >= 0.0 && tok_before_p0 >= 0.0,
              "T12b: LaneScheduler P0 drains when tokens=0 and deducts to floor >= 0");
        // Verify quality_min < 0.90 halves refill rate (128 KB/s vs 256 KB/s)
        bin::LaneScheduler norm_s, deg_s;
        norm_s.token_bucket = true;
        deg_s.token_bucket = true;
        deg_s.quality_min = 0.80f;
        for (int i = 0; i < 32; ++i)
        {
            norm_s.push(bin::kLaneP1, p1_1kb);
            deg_s.push(bin::kLaneP1, p1_1kb);
        }
        size_t norm_cnt = 0, deg_cnt = 0;
        norm_s.drain(10.0, norm_s.default_tick_budget, [&](const std::string &, uint8_t) {});
        deg_s.drain(10.0, deg_s.default_tick_budget, [&](const std::string &, uint8_t) {});
        norm_s.drain(10.040, norm_s.default_tick_budget, [&](const std::string &, uint8_t) { ++norm_cnt; });
        deg_s.drain(10.040, deg_s.default_tick_budget, [&](const std::string &, uint8_t) { ++deg_cnt; });
        check(norm_cnt >= 9 && deg_cnt >= 4 && deg_cnt <= 6 && deg_cnt < norm_cnt,
              "T12c: quality_min < 0.90 halves LaneScheduler refill rate");
    }

    // T13: LinkMetrics loopback proxy exclusion + T_PING {"ts","pong":1} RTT + legacy {} T_PING compat
    {
        proto::LinkMetrics lm;
        lm.is_loopback = true;
        lm.proxy_active = false;
        lm.rtt_ms = -1.0;
        check(lm.is_lan(), "T13a: LinkMetrics non-proxy loopback is LAN tier");
        lm.proxy_active = true;
        lm.rtt_ms = 60.0;
        check(!lm.is_lan(), "T13b: LinkMetrics proxy_active=true on loopback with rtt=60 is WAN tier (not LAN)");
        lm.rtt_ms = -1.0;
        check(!lm.is_lan(), "T13c: LinkMetrics proxy_active=true on loopback with unmeasured rtt is WAN tier");
        lm.rtt_ms = 2.0;
        check(lm.is_lan(), "T13d: LinkMetrics rtt <= 3ms is LAN tier even behind proxy");

        auto pick_port = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        auto clock_s = [] { return double(GetTickCount64()) / 1000.0; };
        const int hp = pick_port(), cp = pick_port();
        fs::path hd = d / "t13_h", cd = d / "t13_c";
        fs::create_directories(hd);
        fs::create_directories(cd);
        Config hc;
        hc.role = "host";
        hc.listen = hp;
        hc.peer_host = "127.0.0.1";
        hc.peer_port = cp;
        hc.dir = hd.wstring();
        hc.loop_ms = 5;
        hc.local_only = true;
        Config cc = hc;
        cc.role = "client";
        cc.listen = cp;
        cc.peer_port = hp;
        cc.dir = cd.wstring();
        Net hnet, cnet;
        check(hnet.start(hc, [](const std::string &) {}) && cnet.start(cc, [](const std::string &) {}),
              "T13e: ping RTT 1v1 pair started");
        double t0 = clock_s();
        while (clock_s() - t0 < 2.5 && (hnet.stats().rtt_ms < 0.0 || cnet.stats().rtt_ms < 0.0))
            Sleep(10);
        const Stats hst = hnet.stats(), cst = cnet.stats();
        check(hst.rtt_ms >= 0.0 && hst.rtt_ms < 50.0 && cst.rtt_ms >= 0.0 && cst.rtt_ms < 50.0,
              "T13f: T_PING {\"ts\",\"pong\":1} populates real sub-50ms loopback rtt_ms");
        // Send a legacy empty {} T_PING directly -> 0 badpeer
        {
            SOCKET raw = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            dst.sin_port = htons((u_short)hp);
            std::string lping = proto::pack(proto::T_PING, js::V::Object());
            sendto(raw, lping.data(), (int)lping.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
            closesocket(raw);
            Sleep(30);
        }
        check(hnet.stats().badpeer == 0 && cnet.stats().badpeer == 0, "T13g: legacy {} T_PING triggers 0 badpeer");
        hnet.stop();
        cnet.stop();
    }

    // T14: Merged SxSendCursor sliding-window + 1,750 KB/s LAN + 128 KB/s shared WAN pool + T_SXI "rate" hint
    {
        auto pkg = std::make_shared<std::string>(6u * 1024u * 1024u, 'Z');
        const uint32_t crc = z::crc32(*pkg);
        const uint32_t total = static_cast<uint32_t>((pkg->size() + proto::SX_CH - 1) / proto::SX_CH);

        // T14a: Incremental 10 ms T_SXW bursts never overwrite queued chunks and never ask twice for a chunk the
        // receiver already has; 1,750 KB/s LAN < 4.0s. The client's want window still overlaps the in-flight
        // queue, but it skips the prefix it has already received.
        proto::SxSendCursor cur;
        proto::SxStats sxst;
        std::vector<uint8_t> seen(total, 0), sent_bm(total, 0);
        uint32_t unique_rx = 0, dup_rx = 0, sxi_rate_seen = 0;
        double sim_t = 100.0;
        uint32_t win_lo = 0;
        double last_want_t = -1.0;
        auto send_ok = [&](const std::string &dg) -> bool {
            if (dg.size() >= 4 && (uint8_t)dg[3] == proto::T_SXI)
            {
                uint8_t typ = 0;
                js::V o;
                std::string err;
                if (proto::unpack(dg, typ, o, err) == proto::Unpack::ok)
                    if (const js::V *rv = o.get("rate"); rv && rv->is_num())
                        sxi_rate_seen = static_cast<uint32_t>(rv->num());
                return true;
            }
            if (dg.size() >= 16 && (uint8_t)dg[3] == proto::T_SXC)
            {
                uint32_t idx = 0;
                std::memcpy(&idx, dg.data() + 12, 4);
                if (idx < total)
                {
                    sent_bm[idx] = 1;
                    if (!seen[idx])
                    {
                        seen[idx] = 1;
                        ++unique_rx;
                    }
                    else
                        ++dup_rx;
                }
            }
            return true;
        };
        while (sim_t - 100.0 < 4.5 && unique_rx < total)
        {
            while (win_lo < total && sent_bm[win_lo])
                ++win_lo;
            if (win_lo < total && sim_t - last_want_t >= 0.0099)
            {
                last_want_t = sim_t;
                js::V w = js::V::Object();
                w.set("id", js::V::Str("4242"));
                js::V rs = js::V::Arr();
                js::V pair = js::V::Arr();
                pair.a.push_back(js::V::Int(win_lo));
                pair.a.push_back(js::V::Int(std::min<uint32_t>(total - 1, win_lo + 63)));
                rs.a.push_back(std::move(pair));
                w.set("r", std::move(rs));
                cur.enqueue("4242", pkg, crc, w, sim_t, 1750ll * 1024ll, send_ok);
                win_lo += 32; // 50% overlap every 10 ms!
            }
            cur.drain(sim_t, 1750.0 * 1024.0, 12.0 * 1024.0, send_ok, sxst);
            sim_t += 0.002;
        }
        const bool t14a_ok = unique_rx == total && dup_rx == 0 && !cur.active() && (sim_t - 100.0) < 3.8 &&
                             sxi_rate_seen == 1750u * 1024u;
        if (!t14a_ok)
            std::printf("  [T14a] unique=%u/%u dup=%u active=%d t=%.2f rate=%u\n", unique_rx, total, dup_rx,
                        cur.active() ? 1 : 0, sim_t - 100.0, sxi_rate_seen);
        check(
            t14a_ok,
            "T14a: SxSendCursor merges overlapping 10ms T_SXW bursts with 0 drops/dups and finishes 6 MB in <3.8s LAN");

        // T14b: End-to-end SaveXfer + SxSendCursor::drain at 32 KB/s (4x WAN share) with T_SXI "rate" hint +
        // retry_floor_
        fs::path sxd = d / "t14_cli";
        fs::create_directories(sxd);
        auto pkg160 = std::make_shared<std::string>(160u * 1024u, 'W');
        for (size_t k = 0; k < pkg160->size(); ++k)
            (*pkg160)[k] = static_cast<char>('A' + (k % 26));
        const uint32_t crc160 = z::crc32(*pkg160);
        const uint32_t tot160 = static_cast<uint32_t>((pkg160->size() + proto::SX_CH - 1) / proto::SX_CH);
        proto::SaveXfer cli_sx(sxd.wstring(), [](const std::string &) {});
        proto::SxSendCursor srv_cur;
        proto::SxStats srv_sxst;
        int64_t init_req_span = 0, max_req_span = 0;
        double wan_t = 10.0;
        std::deque<std::pair<double, std::string>> to_cli;
        auto srv_send = [&](const std::string &dg) -> bool {
            to_cli.emplace_back(wan_t + 0.040, dg); // 40 ms one-way latency
            return true;
        };
        auto cli_send = [&](const std::string &dg) -> bool {
            uint8_t typ = 0;
            js::V o;
            std::string err;
            if (proto::unpack(dg, typ, o, err) == proto::Unpack::ok && typ == proto::T_SXW)
            {
                if (const js::V *rv = o.get("r"); rv && rv->t == js::V::array)
                {
                    int64_t span = 0;
                    for (const auto &p : rv->a)
                        if (p.t == js::V::array && p.a.size() == 2)
                            span += (int64_t)(p.a[1].num() - p.a[0].num() + 1);
                    if (init_req_span == 0)
                        init_req_span = span;
                    max_req_span = std::max(max_req_span, span);
                }
                srv_cur.enqueue("9001", pkg160, crc160, o, wan_t + 0.040, 32768, srv_send);
            }
            return true;
        };
        put(sxd / "sx_want.txt", "9001\n");
        while (wan_t < 22.0 && !fs::exists(sxd / "sx_in.pkg"))
        {
            while (!to_cli.empty() && to_cli.front().first <= wan_t)
            {
                cli_sx.feed_checked(to_cli.front().second, cli_send);
                to_cli.pop_front();
            }
            cli_sx.tick_checked(wan_t, cli_send);
            srv_cur.drain(wan_t, 32768.0, 12.0 * 1024.0, srv_send, srv_sxst);
            wan_t += 0.005;
        }
        std::printf("  [T14b] exists=%d init=%lld max_span=%lld dup=%llu done=%llu wan_t=%.2f\n",
                    (int)fs::exists(sxd / "sx_in.pkg"), (long long)init_req_span, (long long)max_req_span,
                    (unsigned long long)cli_sx.stats.dup, (unsigned long long)cli_sx.stats.done, wan_t);
        check(
            fs::exists(sxd / "sx_in.pkg") && get(sxd / "sx_in.pkg") == *pkg160 && init_req_span == proto::SX_WIN_MIN &&
                max_req_span > 0 && max_req_span <= 14 && cli_sx.stats.dup == 0 && cli_sx.stats.done == 1 &&
                cli_sx.stats.recv == tot160,
            "T14b: 32 KB/s WAN end-to-end SaveXfer + SxSendCursor completes byte-identical with 0 dups and cap <= 14");
    }

    // T15: Phase-3 LaneDeltaTx + Assembler fuzz (cumulative ACK #23, hold_until_ack #HC, >=1.5*rtt pacing,
    //      "p0_only":1 pass-through, and 3-client Hub::fan_out bundled 30 Hz T_PEER)
    {
        // T15a: Cumulative-ACK safety (#23) + hold_until_ack + RTO pacing under 5% loss / 80ms RTT / 30ms jitter
        proto::LaneDeltaTx tx;
        tx.lane = 2;
        proto::Assembler rx;
        std::mt19937 rng(20261209u);
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        // Step 1: exact #23 repro — seq=1 (#A:1) dropped, seq=2 triggered by #B:2 before RTO -> MUST still include #A:1
        std::string pkt1, pkt2;
        bool e1 = tx.update_and_collect({{"A", "1"}}, 1.000, 0.080, pkt1);
        bool e2 = tx.update_and_collect({{"A", "1"}, {"B", "2"}}, 1.020, 0.080, pkt2);
        std::string rx_err;
        // Drop pkt1, deliver pkt2 -> rx must reconstruct base T_HDR + pkt2 and retain BOTH A=1 and B=2
        js::V base_hdr = js::V::Object();
        base_hdr.set("sid", js::V::Str("fuz"));
        base_hdr.set("f", js::V::Int(1));
        base_hdr.set("t", js::V::Real(1.0));
        base_hdr.set("x", js::V::Real(0.0));
        base_hdr.set("y", js::V::Real(0.0));
        base_hdr.set("z", js::V::Real(0.0));
        base_hdr.set("frag", js::V::Int(4));
        base_hdr.set("x1", js::V::Str("#H:h,v1,b1,Medium,s1"));
        base_hdr.set("ids", js::V::Arr());
        rx.feed(proto::pack(proto::T_HDR, base_hdr), 1.0, rx_err);
        auto feed_rc = rx.feed(pkt2, 1.040, rx_err);
        std::string out_json;
        rx.render({}, 1.040, 0.0, out_json);
        tx.on_ack(rx.rx_seq(2));
        check(e1 && e2 && feed_rc == proto::Assembler::Err::none && rx.rx_seq(2) == 2 &&
                  out_json.find("#A:1") != std::string::npos && out_json.find("#B:2") != std::string::npos,
              "T15a: LaneDeltaTx includes prior unacked slots so cumulative ACK never drops A after B");

        // T15 empty-snapshot sentinel: an emptied snapshot only reaches the peer as a non-empty sentinel. The assembler
        // erases a tag whose payload is empty, so '#AR:' / '#CL:' never show up as "now empty"; '-' is carried through
        // verbatim on both lanes and the later omission still tombstones it.
        for (int lane = 1; lane <= 2; ++lane)
        {
            const std::string tag = lane == 1 ? "AR" : "CL";
            const std::string full = lane == 1 ? "7;Soul;5050;300;100" : "BP_AI_Human_C_1,5100,100,0,1,1,0,Bread*1";
            proto::LaneDeltaTx ltx;
            ltx.lane = static_cast<uint8_t>(lane);
            proto::Assembler lrx;
            std::string lerr, pk, ren;
            lrx.feed(proto::pack(proto::T_HDR, base_hdr), 1.0, lerr);
            auto step = [&](const std::string &val, double now) {
                std::vector<std::pair<std::string, std::string>> cur;
                if (!val.empty())
                    cur.push_back({tag, val});
                const bool sent = ltx.update_and_collect(cur, now, 0.020, pk);
                if (sent)
                    lrx.feed(pk, now + 0.001, lerr);
                ltx.on_ack(lrx.rx_seq(lane));
                ren.clear();
                lrx.render({}, now + 0.002, 0.0, ren);
                return sent;
            };
            const bool s1 = step(full, 2.0);
            const bool has_full = ren.find("#" + tag + ":" + full) != std::string::npos;
            const bool s2 = step("", 3.0); // old behaviour: empty payload is erased, no "now empty" signal
            const bool erased = ren.find("#" + tag + ":") == std::string::npos;
            step(full, 4.0);
            const bool s4 = step("-", 5.0);
            const bool has_dash =
                ren.find("#" + tag + ":-") != std::string::npos && ren.find(full) == std::string::npos;
            const bool s5 = step("", 6.0);
            const bool gone = ren.find("#" + tag + ":") == std::string::npos;
            check(s1 && has_full && s2 && erased && s4 && has_dash && s5 && gone,
                  lane == 1
                      ? "T15 empty snapshot: lane 1 carries '#AR:-' through the assembler; omission tombstones it"
                      : "T15 empty snapshot: lane 2 carries '#CL:-' through the assembler; omission tombstones it");
        }

        // The host's lane splitter keeps '#CL:-' and a following '#CLX:' as two lane-2 tags, and an empty
        // payload stays empty (the case the assembler erases).
        {
            std::string p0;
            std::vector<std::pair<std::string, std::string>> p1, p2;
            proto::split_x1_lanes("#AR:-#CL:-#CLX:BP_AI_Human_C_7#AL:", nullptr, p0, p1, p2);
            check(p0.empty() && p1.size() == 2 && p1[0] == std::make_pair(std::string("AR"), std::string("-")) &&
                      p1[1] == std::make_pair(std::string("AL"), std::string()) && p2.size() == 2 &&
                      p2[0] == std::make_pair(std::string("CL"), std::string("-")) &&
                      p2[1] == std::make_pair(std::string("CLX"), std::string("BP_AI_Human_C_7")),
                  "T15 empty snapshot: lane splitter keeps '#CL:-' beside '#CLX:' and leaves a bare '#AL:' empty");
        }

        // Step 2: Fuzz 1-tick #HC under 5% loss, 80ms RTT, 30ms jitter + verify RTO pacing >= 1.5*rtt (0.120s)
        struct InFlight
        {
            double deliver_at;
            std::string pkt;
        };
        std::vector<InFlight> wire_to_rx;
        std::vector<std::pair<double, uint32_t>> wire_acks;
        bool saw_hc_at_rx = false;
        double last_retrans_at = -1.0;
        double min_retrans_gap = 1e9;
        for (int step = 0; step < 150; ++step)
        {
            double now = 2.0 + step * 0.033;
            // Deliver due ACKs
            for (auto it = wire_acks.begin(); it != wire_acks.end();)
            {
                if (now >= it->first)
                {
                    tx.on_ack(it->second);
                    it = wire_acks.erase(it);
                }
                else
                    ++it;
            }
            // Deliver due packets
            for (auto it = wire_to_rx.begin(); it != wire_to_rx.end();)
            {
                if (now >= it->deliver_at)
                {
                    std::string err;
                    rx.feed(it->pkt, now, err);
                    std::string ren;
                    if (rx.render({}, now, 0.0, ren) && ren.find("#HC:hit_pulse") != std::string::npos)
                        saw_hc_at_rx = true;
                    wire_acks.push_back({now + 0.040 + 0.015 * u01(rng), rx.rx_seq(2)});
                    it = wire_to_rx.erase(it);
                }
                else
                    ++it;
            }
            std::vector<std::pair<std::string, std::string>> cur;
            cur.push_back({"A", "1"});
            if (step == 5)
                cur.push_back({"HC", "hit_pulse"}); // 1-tick pulse!
            if (step >= 10 && step <= 14)
                cur.push_back({"K", "lock1"});
            std::string pkt;
            if (tx.update_and_collect(cur, now, 0.080, pkt))
            {
                // Drop step 5's initial #HC packet deterministically + 5% random loss afterwards
                bool drop_pkt = (step == 5) || (u01(rng) < 0.05);
                if (!drop_pkt)
                    wire_to_rx.push_back({now + 0.040 + 0.030 * u01(rng), pkt});
                if (step > 5 && step < 10)
                {
                    if (last_retrans_at > 0.0)
                        min_retrans_gap = std::min(min_retrans_gap, now - last_retrans_at);
                    last_retrans_at = now;
                }
            }
        }
        std::string final_ren;
        rx.render({}, 8.0, 0.0, final_ren);
        check(saw_hc_at_rx && final_ren.find("#HC:") == std::string::npos &&
                  final_ren.find("#K:") == std::string::npos && min_retrans_gap >= 0.119,
              "T15b: 1-tick #HC survives loss (hold_until_ack), RTO >= 1.5*rtt pacing, #K tombstone never sticks");

        // T15c: "p0_only": 1 pass-through skips P1/P2 emission and strips wire-only keys on render
        js::V p0doc = js::V::Object();
        p0doc.set("v", js::V::Int(proto::PROTO));
        p0doc.set("sid", js::V::Str("fuz"));
        p0doc.set("f", js::V::Int(2));
        p0doc.set("t", js::V::Real(2.0));
        p0doc.set("x", js::V::Real(1.0));
        p0doc.set("y", js::V::Real(2.0));
        p0doc.set("z", js::V::Real(3.0));
        p0doc.set("p0_only", js::V::Int(1));
        p0doc.set("x1", js::V::Str("#H:h,v1,b1,Medium,s1#ND:shot1#K:sticky"));
        p0doc.set("need", js::V::Str(""));
        p0doc.set("apps", js::V::Arr());
        p0doc.set("npcs", js::V::Arr());
        proto::Sender psnd;
        proto::AppCache pac;
        std::vector<const proto::AppCache *> phv{&pac};
        std::vector<bool> plviews{true};
        std::vector<std::string> pcom, phdrs;
        std::vector<std::vector<std::pair<std::string, std::string>>> pp1, pp2;
        bool is_p0 = false;
        std::string pmsg;
        auto perr = psnd.split_n(js::dumps(p0doc, true), 2.0, phv, pcom, phdrs, pmsg, nullptr, nullptr, false, nullptr,
                                 nullptr, nullptr, true, nullptr, &plviews, nullptr, &pp1, &pp2, nullptr, &is_p0);
        check(perr == proto::Sender::Err::none && is_p0 && pp1[0].empty() && pp2[0].empty() && pcom.empty(),
              "T15c: p0_only=1 passes T_HDR through without running P1/P2 delta tags or apps/npcs");

        // T15d: 3-client Hub::fan_out bundles 30 Hz T_PEER inside <= 120 m
        auto pick_port = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        auto clock_s = [] { return double(GetTickCount64()) / 1000.0; };
        const int hport = pick_port(), cp1 = pick_port(), cp2 = pick_port(), cp3 = pick_port();
        fs::path hdir = d / "t15_h", d1 = d / "t15_c1", d2 = d / "t15_c2", d3 = d / "t15_c3";
        fs::create_directories(hdir);
        fs::create_directories(d1);
        fs::create_directories(d2);
        fs::create_directories(d3);
        Config hcfg;
        hcfg.role = "host";
        hcfg.maxclients = 3;
        hcfg.listen = hport;
        hcfg.peer_host = "127.0.0.1";
        hcfg.peer_port = cp1;
        hcfg.dir = hdir.wstring();
        hcfg.loop_ms = 5;
        hcfg.local_only = true;
        hcfg.netbin = true;
        auto mk_cli = [&](int lp, const fs::path &cd) {
            Config c = hcfg;
            c.role = "client";
            c.maxclients = 1;
            c.listen = lp;
            c.peer_port = hport;
            c.dir = cd.wstring();
            return c;
        };
        Net hub3, c1, c2, c3;
        hub3.start(hcfg, [](const std::string &) {});
        c1.start(mk_cli(cp1, d1), [](const std::string &) {});
        c2.start(mk_cli(cp2, d2), [](const std::string &) {});
        c3.start(mk_cli(cp3, d3), [](const std::string &) {});
        auto send_cli = [&](Net &n, const char *sid, int fnum, double xcm) {
            js::V o = js::V::Object();
            o.set("v", js::V::Int(proto::PROTO));
            o.set("sid", js::V::Str(sid));
            o.set("f", js::V::Int(fnum));
            o.set("t", js::V::Real((double)fnum * 0.033));
            o.set("x", js::V::Real(xcm));
            o.set("y", js::V::Real(0.0));
            o.set("z", js::V::Real(0.0));
            o.set("x1", js::V::Str("#H:cli,v1,b1,Medium,s1"));
            o.set("need", js::V::Str(""));
            o.set("apps", js::V::Arr());
            o.set("npcs", js::V::Arr());
            n.put_out(js::dumps(o, true));
        };
        send_cli(hub3, "h3", 1, 0.0);
        send_cli(c1, "c1", 1, 100.0);
        send_cli(c2, "c2", 1, 200.0);
        send_cli(c3, "c3", 1, 300.0);
        double tw = clock_s(), nudgedAt = tw;
        while (clock_s() - tw < 2.5 && hub3.stats().conns < 3)
        {
            if (clock_s() - nudgedAt >= 0.05)
            {
                nudgedAt = clock_s();
                send_cli(c1, "c1", 1, 100.0);
                send_cli(c2, "c2", 1, 200.0);
                send_cli(c3, "c3", 1, 300.0);
            }
            Sleep(10);
        }
        send_cli(hub3, "h3", 2, 0.0);
        for (int f = 2; f <= 16; ++f)
        {
            send_cli(c1, "c1", f, 100.0 + f * 5.0);
            send_cli(c2, "c2", f, 200.0 + f * 5.0);
            send_cli(hub3, "h3", f + 1, 0.0);
            Sleep(35);
        }
        Sleep(100);
        const Stats h3st = hub3.stats();
        const Stats c2st = c2.stats(), c3st = c3.stats();
        std::printf(
            "  [T15d] conns=%d h_lanes=%d peer_tx=%llu bundle=%llu c2_prx=%llu c3_prx=%llu c2_lanes=%d c3_lanes=%d\n",
            h3st.conns, (int)h3st.view_peer_lanes[0], (unsigned long long)h3st.peer_tx,
            (unsigned long long)h3st.dg_n[proto::T_BUNDLE], (unsigned long long)c2st.peer_rx,
            (unsigned long long)c3st.peer_rx, (int)c2st.view_peer_lanes[0], (int)c3st.view_peer_lanes[0]);
        check(h3st.conns == 3 && h3st.view_peer_lanes[0] && h3st.peer_tx >= 20 && h3st.dg_n[proto::T_BUNDLE] >= 1 &&
                  c2st.peer_rx >= 8 && c3st.peer_rx >= 8 && c2st.view_peer_lanes[0] && c3st.view_peer_lanes[0],
              "T15d: 3-client Hub::fan_out bundles close-tier (>10Hz) T_PEER and exposes view_peer_lanes");
        c1.stop();
        c2.stop();
        c3.stop();
        hub3.stop();
    }

    // T15q: Hub::fan_out lanes T_PEER frames. A frame whose relayed x1 carries a fast-lane tag goes to P0 while its
    // source has budget, then falls back to P1; a frame with only slower tags stays on P1.
    {
        std::string tsv = "k1\tk2\tt\tv\n";
        for (const char *t : {"sH", "sMV", "sK"})
            tsv += std::string(t) + "\tslane\ti\t" + (std::string(t) == "sK" ? "1" : "0") + "\n";
        Config pc;
        pc.role = "host";
        pc.maxclients = 3;
        pc.peer_gap = 0.0;
        pc.relay_tags = {"@W", "H", "MV", "K"};
        pc.tag_lanes = s2r::tag_lanes_d1(tsv);
        pc.dir = (d / "t15q").wstring();
        Hub ph(pc);
        ph.was_netbin = true;
        ph.send = [](const std::string &, const sockaddr_in &) { return true; };
        for (int i = 0; i < 3; ++i)
        {
            auto &k = ph.c[(size_t)i];
            k.used = k.up = k.peer_bundle = k.peer_lanes = true;
        }
        int fno = 0;
        auto feed = [&](int slot, const char *x1, double now) {
            js::V o = js::V::Object();
            o.set("sid", js::V::Str("q" + std::to_string(slot)));
            o.set("f", js::V::Int(++fno));
            o.set("t", js::V::Real(fno * 0.01));
            o.set("x", js::V::Real(0.0));
            o.set("y", js::V::Real(0.0));
            o.set("z", js::V::Real(0.0));
            o.set("x1", js::V::Str(x1));
            std::string err;
            ph.c[(size_t)slot].asmb.feed(proto::pack(proto::T_HDR, o), now, err);
        };
        // Drains the recipient's queue and counts frames and bytes per lane.
        size_t p0_bytes = 0;
        auto drain = [&](int slot, double now, int cnt[3]) {
            ph.c[(size_t)slot].lanes.drain(now, 1 << 20, [&](const std::string &dg, uint8_t l) {
                ++cnt[l];
                if (l == 0)
                    p0_bytes += dg.size();
            });
        };
        int cnt[3] = {};
        feed(0, "head#MV:1", 10.0);
        feed(1, "head#K:1", 10.0);
        ph.fan_out(10.0);
        drain(2, 10.0, cnt);
        check(cnt[0] == 1 && cnt[1] == 1 && cnt[2] == 0,
              "T15q: T_PEER with a fast-lane tag rides P0, one with only slower tags stays on P1");

        int burst[3] = {};
        for (int i = 0; i < 200; ++i)
        {
            const double now = 10.1 + i * 0.002;
            feed(0, "head#MV:1", now);
            ph.fan_out(now);
            drain(2, now, burst);
        }
        check(burst[0] >= 10 && burst[1] >= 100 && p0_bytes <= s2r::PeerP0Cap::kBytesPerWindow,
              "T15q: fast-lane T_PEER bytes per source stay under the budget and the rest fall back to P1");
        int again[3] = {};
        feed(0, "head#MV:1", 12.0);
        ph.fan_out(12.0);
        drain(2, 12.0, again);
        check(again[0] == 1, "T15q: the fast-lane budget refills after its window");
        // Frames of one source reach the recipient in order even when P1 holds older ones: an urgent frame behind a
        // queued P1 frame stays on P1, including after the fast-lane budget ran out and refilled.
        {
            auto drain_f = [&](double now, std::vector<int64_t> &fs) {
                ph.c[2].lanes.drain(now, 1 << 20, [&](const std::string &dg, uint8_t) {
                    uint8_t typ = 0;
                    js::V h;
                    std::string uerr;
                    if (proto::unpack(dg, typ, h, uerr) == proto::Unpack::ok && typ == proto::T_PEER)
                        fs.push_back((int64_t)h.get("f")->num());
                });
            };
            std::vector<int64_t> fs;
            feed(0, "head#K:1", 20.0);
            ph.fan_out(20.0);
            feed(0, "head#MV:1", 20.01);
            ph.fan_out(20.01);
            drain_f(20.01, fs);
            check(fs.size() == 2 && fs[0] < fs[1], "T15q: an urgent frame does not overtake a queued P1 frame");

            fs.clear();
            double now = 30.0;
            int guard = 0;
            while (ph.c[2].lanes.queued(bin::kLaneP1) == 0 && guard++ < 200)
            {
                now += 0.002;
                feed(0, "head#MV:1", now);
                ph.fan_out(now);
            }
            now += 1.5;
            feed(0, "head#MV:1", now);
            ph.fan_out(now);
            drain_f(now, fs);
            bool ascending = fs.size() > 2;
            for (size_t i = 1; i < fs.size(); ++i)
                ascending = ascending && fs[i - 1] < fs[i];
            check(ascending && ph.c[2].lanes.stats.p1_drop == 0,
                  "T15q: after the budget ran out and refilled, frames still drain in order with none dropped");

            fs.clear();
            feed(0, "head#MV:1", now + 0.01);
            ph.fan_out(now + 0.01);
            int c3[3] = {};
            drain(2, now + 0.01, c3);
            check(c3[0] == 1, "T15q: once P1 is empty an urgent frame is promoted again");
        }
        // A recipient's per-source state must not outlive the source's slot: the next peer in that slot starts with a
        // full fast-lane budget and no queued position.
        {
            ph.say = [](const std::string &) {};
            auto reseat = [&](int slot) {
                auto &k = ph.c[(size_t)slot];
                k.used = k.up = k.peer_bundle = k.peer_lanes = true;
            };
            auto empty_all = [&](double now) {
                int junk[3] = {};
                drain(0, now, junk);
                drain(1, now, junk);
                drain(2, now, junk);
            };
            double t = 60.0;
            for (int i = 0; i < 200; ++i)
            {
                t += 0.002;
                feed(0, "head#MV:1", t);
                ph.fan_out(t);
            }
            empty_all(t);
            t += 0.01;
            feed(0, "head#MV:1", t);
            ph.fan_out(t);
            int spent[3] = {};
            drain(2, t, spent);
            check(spent[0] == 0 && spent[1] == 1, "T15q: the source's fast-lane budget is spent");
            ph.drop(0, "gone");
            reseat(0);
            t += 0.01;
            feed(0, "head#MV:1", t);
            ph.fan_out(t);
            int fresh[3] = {};
            drain(2, t, fresh);
            check(fresh[0] == 1 && fresh[1] == 0,
                  "T15q: a peer taking over a dropped slot gets a fresh fast-lane budget");

            t += 5.0;
            feed(0, "head#K:1", t);
            ph.fan_out(t);
            check(ph.c[2].lanes.queued(bin::kLaneP1) == 1, "T15q: the old peer's frame waits in P1");
            ph.drop(0, "gone");
            reseat(0);
            t += 0.01;
            feed(0, "head#MV:1", t);
            ph.fan_out(t);
            int taken[3] = {};
            drain(2, t, taken);
            check(taken[0] == 1, "T15q: a peer taking over a dropped slot does not queue behind its predecessor");
            empty_all(t);

            // Resetting a recipient's queues forgets the P1 positions its sources held.
            t += 5.0;
            feed(0, "head#K:1", t);
            ph.fan_out(t);
            ph.c[2].reset_lanes();
            t += 0.01;
            feed(1, "head#K:1", t);
            ph.fan_out(t);
            t += 0.01;
            feed(0, "head#MV:1", t);
            ph.fan_out(t);
            int after[3] = {};
            drain(2, t, after);
            check(after[0] == 1, "T15q: an urgent frame is not held back by a P1 frame a lane reset discarded");
        }
        check(s2r::x1_has_urgent_tag("head#K:1", &pc.tag_lanes) == false &&
                  s2r::x1_has_urgent_tag("head", &pc.tag_lanes) == false &&
                  s2r::x1_has_urgent_tag("head#K:1#H:x", &pc.tag_lanes) == true,
              "T15q: the world prefix and slower tags are not urgent");
    }

    // T15p: a paused lane holds back the due check of non-bootstrap tags; a first send still goes out. The bootstrap
    // resend carries every unacked slot, so the held tag rides along.
    {
        proto::LaneDeltaTx tx;
        tx.lane = 1;
        std::string pkt;
        const std::vector<std::pair<std::string, std::string>> tags{{"HLD", "a"}, {"MV", "x"}};
        check(tx.update_and_collect(tags, 1.0, 0.05, pkt) && pkt.find("#MV:x") != std::string::npos,
              "T15p: a first send goes out on an unpaused lane");
        check(tx.poll_retransmit(2.0, 0.05, pkt, true) && pkt.find("#HLD:a") != std::string::npos &&
                  pkt.find("#MV:x") != std::string::npos,
              "T15p: a paused lane resends the bootstrap tag and carries the held tag with it");
        check(tx.poll_retransmit(3.0, 0.05, pkt) && pkt.find("#MV:x") != std::string::npos,
              "T15p: an unpaused lane resends the held tag");
    }

    // Paused lane: a paused bootstrap resend carries every unacked slot, so a cumulative ack of its seq cannot skip
    // one.
    {
        proto::LaneDeltaTx tx;
        tx.lane = 1;
        std::string pkt1, pkt2, pkt3;
        const double t0 = 1.0;
        const std::vector<std::pair<std::string, std::string>> tags{{"HLD", "a"}, {"RS", "payload"}};
        check(tx.update_and_collect(tags, t0, 0.05, pkt1, true) && pkt1.find("#RS:payload") != std::string::npos,
              "paused lane: first send of a non-bootstrap tag goes out");
        // Seq 1 is lost and never acked.
        check(tx.poll_retransmit(t0 + 0.25, 0.05, pkt2, true) && pkt2.find("#HLD:a") != std::string::npos &&
                  pkt2.find("#RS:payload") != std::string::npos,
              "paused lane: paused bootstrap resend carries held #RS");
        check(tx.poll_retransmit(t0 + 0.50, 0.05, pkt3, true) && pkt3.find("#RS:payload") != std::string::npos,
              "paused lane: second paused bootstrap resend still carries #RS");
        tx.on_ack(3);
        check(!tx.poll_retransmit(t0 + 1.0, 0.05, pkt3, false),
              "paused lane: ack of the carrying seq leaves nothing unacked");
    }

    // Paused lane: holds back a non-bootstrap tag whose first send was lost; an unpaused lane resends it.
    {
        proto::LaneDeltaTx tx;
        tx.lane = 1;
        std::string pkt;
        const std::vector<std::pair<std::string, std::string>> tags{{"RS", "payload"}};
        check(tx.update_and_collect(tags, 1.0, 0.05, pkt, true) && pkt.find("#RS:payload") != std::string::npos,
              "paused lane: first send of a non-bootstrap tag on a paused lane goes out");
        check(!tx.poll_retransmit(2.0, 0.05, pkt, true),
              "paused lane: does not resend a non-bootstrap tag while paused");
        check(tx.poll_retransmit(2.0, 0.05, pkt, false) && pkt.find("#RS:payload") != std::string::npos,
              "paused lane: unpaused lane resends the held non-bootstrap tag");
    }

    // Wired pause_retx over live UDP in both 1v1 and Hub modes: loading peer (iw=0) holds back idle and send-path
    // retransmits of an unacked non-bootstrap tag, and iw=1 resumes them.
    {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        auto pick_port = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        auto run_paused_wire = [&](int maxclients, const char *mode) {
            SOCKET peer = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in pa{};
            pa.sin_family = AF_INET;
            pa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            pa.sin_port = 0;
            bind(peer, reinterpret_cast<sockaddr *>(&pa), sizeof(pa));
            int pal = sizeof(pa);
            getsockname(peer, reinterpret_cast<sockaddr *>(&pa), &pal);
            const int peer_port = ntohs(pa.sin_port);
            u_long nb = 1;
            ioctlsocket(peer, FIONBIO, &nb);

            const int host_port = pick_port();
            sockaddr_in ha{};
            ha.sin_family = AF_INET;
            ha.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ha.sin_port = htons(static_cast<u_short>(host_port));

            fs::path hd = d / (std::string("paused_wire_") + mode);
            fs::remove_all(hd, ec);
            fs::create_directories(hd);

            Config hc;
            hc.role = "host";
            hc.maxclients = maxclients;
            hc.listen = host_port;
            hc.peer_host = "127.0.0.1";
            hc.peer_port = peer_port;
            hc.dir = hd.wstring();
            hc.loop_ms = 5;
            hc.local_only = true;
            hc.netbin = true;
            hc.tag_lanes = {{"RS", uint8_t{1}}};

            Net host;
            const bool started = host.start(hc, [](const std::string &) {});

            auto send_peer_hdr = [&](int fnum, int iw) {
                js::V ph = js::V::Object();
                ph.set("v", js::V::Int(proto::PROTO));
                ph.set("sid", js::V::Str(std::string("pw-") + mode));
                ph.set("f", js::V::Int(fnum));
                ph.set("t", js::V::Real(static_cast<double>(fnum) * 0.1));
                ph.set("frag", js::V::Int(4));
                ph.set("iw", js::V::Int(iw));
                ph.set("x", js::V::Real(0.0));
                ph.set("y", js::V::Real(0.0));
                ph.set("z", js::V::Real(0.0));
                ph.set("x1", js::V::Str("#H:cli,v1,b1,Medium,c1"));
                ph.set("need", js::V::Str(""));
                ph.set("ids", js::V::Arr());
                std::string dg = proto::pack(proto::T_HDR, ph);
                sendto(peer, dg.data(), static_cast<int>(dg.size()), 0, reinterpret_cast<sockaddr *>(&ha), sizeof(ha));
            };
            auto send_host_out = [&](int fnum, double ts) {
                js::V o = js::V::Object();
                o.set("v", js::V::Int(proto::PROTO));
                o.set("sid", js::V::Str(std::string("pwh-") + mode));
                o.set("f", js::V::Int(fnum));
                o.set("t", js::V::Real(ts));
                o.set("x", js::V::Real(0.0));
                o.set("y", js::V::Real(0.0));
                o.set("z", js::V::Real(0.0));
                o.set("x1", js::V::Str("#H:host,v1,b1,Medium,h1#RS:payload"));
                o.set("need", js::V::Str(""));
                o.set("apps", js::V::Arr());
                o.set("npcs", js::V::Arr());
                host.put_out(js::dumps(o, true));
            };

            int p1_count = 0;
            int max_hdr_f = 0;
            std::string last_p1;
            std::vector<char> rbuf(65536);
            auto handle_pkt = [&](std::string_view pkt) {
                if (pkt.size() < 4 || pkt[0] != 'S' || pkt[1] != '2' || static_cast<uint8_t>(pkt[2]) != proto::PROTO)
                    return;
                const uint8_t typ = static_cast<uint8_t>(pkt[3]);
                if (typ == proto::T_X1_P1)
                {
                    uint8_t lt = 0;
                    uint32_t lseq = 0;
                    std::string body, lerr;
                    if (proto::unpack_x1_lane(pkt, lt, lseq, body, lerr))
                    {
                        ++p1_count;
                        last_p1 = std::move(body);
                    }
                }
                else if (typ == proto::T_HDR)
                {
                    uint8_t ht = 0;
                    js::V ho;
                    std::string herr;
                    if (proto::unpack(pkt, ht, ho, herr) == proto::Unpack::ok)
                    {
                        if (const js::V *fv = ho.get("f"); fv && fv->is_num())
                            max_hdr_f = std::max(max_hdr_f, static_cast<int>(fv->num()));
                    }
                }
            };
            auto drain_peer = [&]() {
                for (;;)
                {
                    sockaddr_in from{};
                    int fl = sizeof(from);
                    int r = recvfrom(peer, rbuf.data(), static_cast<int>(rbuf.size()), 0,
                                     reinterpret_cast<sockaddr *>(&from), &fl);
                    if (r <= 0)
                        break;
                    std::string_view dg(rbuf.data(), static_cast<size_t>(r));
                    if (proto::is_bundle(dg))
                        proto::for_each_bundle_pkt(dg, handle_pkt);
                    else
                        handle_pkt(dg);
                }
            };

            // Admit peer as loading (iw=0) with lane support enabled and never ack lane 1.
            bool peer_ready = false;
            const double t_hand = clock_s();
            double last_nudge = -1e9;
            while (clock_s() - t_hand < 1.5)
            {
                if (clock_s() - last_nudge >= 0.04)
                {
                    last_nudge = clock_s();
                    send_peer_hdr(1, 0);
                }
                drain_peer();
                const Stats st = host.stats();
                if (st.view_peer_lanes[0] && st.view_peer_loading[0])
                {
                    peer_ready = true;
                    break;
                }
                Sleep(5);
            }

            // First send goes out even while the peer is loading.
            send_host_out(1, 1.0);
            const double t_first = clock_s();
            while (clock_s() - t_first < 1.0 && p1_count == 0)
            {
                drain_peer();
                Sleep(5);
            }
            const bool first_ok = p1_count == 1 && last_p1.find("#RS:payload") != std::string::npos;

            // Idle poll window (> 2.5x 100 ms RTO) with no put_out must emit 0 retransmits.
            const int p1_base = p1_count;
            const double t_idle = clock_s();
            while (clock_s() - t_idle < 0.26)
            {
                drain_peer();
                Sleep(5);
            }
            const bool idle_quiet = p1_count == p1_base;

            // Active send path after RTO with unchanged #RS must also emit 0 retransmits.
            send_host_out(2, 2.0);
            const double t_send = clock_s();
            while (clock_s() - t_send < 1.0 && max_hdr_f < 2)
            {
                drain_peer();
                Sleep(5);
            }
            const double t_post = clock_s();
            while (clock_s() - t_post < 0.05)
            {
                drain_peer();
                Sleep(5);
            }
            const bool send_quiet = max_hdr_f >= 2 && p1_count == p1_base;

            // Peer switches to in-world (iw=1): held #RS resumes retransmitting.
            last_p1.clear();
            send_peer_hdr(2, 1);
            const double t_res = clock_s();
            while (clock_s() - t_res < 1.0 && p1_count == p1_base)
            {
                drain_peer();
                Sleep(5);
            }
            const bool resumed = p1_count > p1_base && last_p1.find("#RS:payload") != std::string::npos;

            host.stop();
            closesocket(peer);

            const std::string pfx = std::string("paused wire ") + mode + ": ";
            check(started && peer_ready && first_ok, (pfx + "loading peer receives first #RS on lane 1").c_str());
            check(idle_quiet, (pfx + "idle poll holds back unacked #RS while peer is loading").c_str());
            check(send_quiet, (pfx + "send path holds back unacked #RS after RTO while peer is loading").c_str());
            check(resumed, (pfx + "iw=1 resumes retransmitting held #RS").c_str());
        };
        run_paused_wire(1, "1v1");
        run_paused_wire(2, "hub");
    }

    // T13h: LinkMetrics SDR ping override & Config::sx_wan_kbps=256 default
    {
        Config def;
        check(def.sx_wan_kbps == 256, "T13h: Config::sx_wan_kbps defaults to 256 KB/s");

        proto::LinkMetrics lm;
        check(lm.sdr_ping_ms < 0.0 && !lm.is_lan(), "T13h: default LinkMetrics (sdr_ping_ms=-1, rtt_ms=-1) is WAN");

        lm.proxy_active = true;
        lm.is_loopback = true;
        lm.rtt_ms = 4.5;
        lm.sdr_ping_ms = 0.0;
        check(lm.is_lan(), "T13h: (proxy_active=true, rtt_ms=4.5, sdr_ping_ms=0.0) classifies as LAN");

        lm.sdr_ping_ms = 40.0;
        check(!lm.is_lan(), "T13h: (proxy_active=true, rtt_ms=4.5, sdr_ping_ms=40.0) classifies as WAN");

        lm.sdr_ping_ms = -1.0;
        lm.rtt_ms = 20.0;
        check(!lm.is_lan(), "T13h: sdr_ping_ms=-1 falls back to rtt_ms (20ms -> WAN)");

        lm.rtt_ms = 4.5;
        check(lm.is_lan(), "T13h: sdr_ping_ms=-1 falls back to rtt_ms (4.5ms -> LAN)");

        lm.proxy_active = true;
        lm.is_loopback = false;
        lm.rtt_ms = -1.0;
        lm.sdr_ping_ms = 8.0;
        check(lm.is_lan(), "T13h: sdr_ping_ms=8.0 boundary -> LAN");
        lm.sdr_ping_ms = 8.1;
        check(!lm.is_lan(), "T13h: sdr_ping_ms=8.1 boundary -> WAN");

        lm.sdr_ping_ms = -1.0;
        lm.rtt_ms = 12.0;
        check(lm.is_lan(), "T13h: rtt_ms=12.0 boundary -> LAN");
        lm.rtt_ms = 12.1;
        check(!lm.is_lan(), "T13h: rtt_ms=12.1 boundary -> WAN");

        lm.rtt_ms = -1.0;
        lm.sdr_ping_ms = 50.0;
        check(lm.rtt_s() > 0.049 && lm.rtt_s() < 0.051,
              "T13h: rtt_s() falls back to sdr_ping_ms * 0.001 when rtt_ms < 0");
    }
    // T16: nola::zlib inflate + base_hguid T_SXW + RAM SaveXfer delta transfer (1v1 + Hub)
    {
        // 16a: nola::zlib stored-block roundtrip & guard checks
        const std::string src_payload = "NOLA_ZLIB_TEST_PAYLOAD_0123456789";
        const uint16_t plen = static_cast<uint16_t>(src_payload.size());
        const uint16_t nlen = static_cast<uint16_t>(~plen);
        std::string zblob;
        zblob.push_back(static_cast<char>(0x78));
        zblob.push_back(static_cast<char>(0x01));
        zblob.push_back(static_cast<char>(0x01));
        zblob.push_back(static_cast<char>(plen & 0xFF));
        zblob.push_back(static_cast<char>((plen >> 8) & 0xFF));
        zblob.push_back(static_cast<char>(nlen & 0xFF));
        zblob.push_back(static_cast<char>((nlen >> 8) & 0xFF));
        zblob.append(src_payload);
        const uint32_t adl = nola::zlib::adler32(src_payload);
        zblob.push_back(static_cast<char>((adl >> 24) & 0xFF));
        zblob.push_back(static_cast<char>((adl >> 16) & 0xFF));
        zblob.push_back(static_cast<char>((adl >> 8) & 0xFF));
        zblob.push_back(static_cast<char>(adl & 0xFF));

        std::string zout, zerr;
        std::string dbuf(plen, '\0');
        check(nola::zlib::inflate_zlib(zblob, zout, &zerr, 1024) && zout == src_payload &&
                  nola::zlib::decompress_block(zblob.data(), zblob.size(), dbuf.data(), dbuf.size(), &zerr) &&
                  dbuf == src_payload,
              "T16a: nola::zlib::{inflate_zlib,decompress_block} roundtrip valid RFC 1950 payload");
        check(!nola::zlib::inflate_zlib(zblob, zout, &zerr, plen - 1),
              "T16a: nola::zlib::inflate_zlib rejects output > max_out");
        std::string zbad = zblob;
        zbad.back() ^= 0xFF;
        check(!nola::zlib::decompress_block(zbad.data(), zbad.size(), dbuf.data(), dbuf.size(), &zerr),
              "T16a: nola::zlib::decompress_block rejects corrupt Adler-32");

        // 16b: build_sx_req_line + disk fallback base_hguid= propagation
        const std::string bh1 = "0123456789abcdef0123456789abcdef";
        const std::string bh2 = "fedcba9876543210fedcba9876543210";
        {
            fs::path hd = d / "t16_disk_h", cd = d / "t16_disk_c";
            fs::create_directories(hd);
            fs::create_directories(cd);
            put(cd / "sx_want.txt", "5002 base_hguid=" + bh2 + "\n");
            proto::SaveXfer hx(hd.wstring(), [](const std::string &) {});
            proto::SaveXfer cx(cd.wstring(), [](const std::string &) {});
            std::vector<std::string> w2h, h2w;
            cx.tick(10.0, [&](const std::string &dg) { w2h.push_back(dg); });
            for (const auto &dg : w2h)
                hx.feed(dg, [&](const std::string &dg2) { h2w.push_back(dg2); });
            const std::string req_txt = get(hd / "sx_req.txt");
            check(req_txt.find("5002") != std::string::npos && req_txt.find("base_hguid=" + bh2) != std::string::npos,
                  "T16b: sx_want.txt base_hguid= propagates via T_SXW into host sx_req.txt");
        }

        // 16b2: case-insensitive base_hguid key lookup + SaveXfer::put_pkg cap (<= 8 entries)
        {
            fs::path hd = d / "t16_ram_h";
            fs::create_directories(hd);
            proto::SaveXfer hx(hd.wstring(), [](const std::string &) {});
            const std::string bh_upper = "0123456789ABCDEF0123456789ABCDEF";
            hx.put_pkg("5010", std::string(64, 'A'), bh_upper);
            for (int k = 1; k <= 9; ++k)
                hx.put_pkg(std::to_string(5020 + k), std::string(64, 'B'), {});
            auto ask_for = [&](const std::string &wid, const std::string &bh) {
                js::V o = js::V::Object();
                o.set("id", js::V::Str(wid));
                if (!bh.empty())
                    o.set("base_hguid", js::V::Str(bh));
                js::V r = js::V::Arr();
                js::V pr = js::V::Arr();
                pr.a.push_back(js::V::Int(0));
                pr.a.push_back(js::V::Int(0));
                r.a.push_back(std::move(pr));
                o.set("r", std::move(r));
                std::vector<std::string> tx;
                hx.feed(proto::pack(proto::T_SXW, o), [&](const std::string &dg) { tx.push_back(dg); });
                return tx.size();
            };
            // After putting 5010 + 9 more (total 10, cap 8), 5010 should be evicted and 5029 kept;
            // also verify lowercase bh1 matches uppercase put_pkg key before eviction.
            proto::SaveXfer hx2(hd.wstring(), [](const std::string &) {});
            hx2.put_pkg("5010", std::string(64, 'A'), bh_upper);
            std::vector<std::string> tx2;
            {
                js::V o = js::V::Object();
                o.set("id", js::V::Str("5010"));
                o.set("base_hguid", js::V::Str(bh1));
                js::V r = js::V::Arr();
                js::V pr = js::V::Arr();
                pr.a.push_back(js::V::Int(0));
                pr.a.push_back(js::V::Int(0));
                r.a.push_back(std::move(pr));
                o.set("r", std::move(r));
                hx2.feed(proto::pack(proto::T_SXW, o), [&](const std::string &dg) { tx2.push_back(dg); });
            }
            check(tx2.size() == 2 && ask_for("5010", bh1) == 1 && ask_for("5029", {}) == 2,
                  "T16b2: case-insensitive base_hguid key matches and SaveXfer ram_pkgs_ evicts > 8");
        }

        // 16c: Live UDP 1v1 + Hub RAM SaveXfer delta transfer with zero disk sx_* files
        auto pick_port = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        auto run_ram_sx = [&](int maxclients, const char *tag) {
            const int hp = pick_port(), cp = pick_port();
            fs::path hd = d / (std::string(tag) + "_h"), cd = d / (std::string(tag) + "_c");
            fs::create_directories(hd);
            fs::create_directories(cd);

            Config hc;
            hc.role = "host";
            hc.maxclients = maxclients;
            hc.listen = hp;
            hc.peer_host = "127.0.0.1";
            hc.peer_port = cp;
            hc.dir = hd.wstring();
            hc.loop_ms = 5;
            hc.local_only = true;
            hc.netbin = true;

            Config cc = hc;
            cc.role = "client";
            cc.maxclients = 1;
            cc.listen = cp;
            cc.peer_port = hp;
            cc.dir = cd.wstring();

            std::string expected(20 * 1024, '\0');
            for (size_t i = 0; i < expected.size(); ++i)
                expected[i] = static_cast<char>((i * 131 + 17) & 0xFF);

            Net host, cli;
            std::mutex m_cb;
            std::atomic<int> builder_calls{0};
            std::string seen_wid, seen_bh;
            host.set_sx_ram_builder([&](const std::string &wid, const std::string &bh, std::string &out_buf) {
                {
                    std::lock_guard<std::mutex> g(m_cb);
                    seen_wid = wid;
                    seen_bh = bh;
                }
                const int call_n = ++builder_calls;
                if (call_n == 1)
                {
                    out_buf = "WAIT";
                    return false;
                }
                if (wid == "5001" && bh == bh1)
                {
                    out_buf = expected;
                    return true;
                }
                return false;
            });
            host.start(hc, [](const std::string &) {});
            cli.start(cc, [](const std::string &) {});

            // Trigger handshake so client learns host peer before T_SXW
            auto put_frame = [](Net &n, const char *sid, int f) {
                js::V o = js::V::Object();
                o.set("v", js::V::Int(proto::PROTO));
                o.set("sid", js::V::Str(sid));
                o.set("f", js::V::Int(f));
                o.set("t", js::V::Real((double)f * 0.05));
                o.set("x", js::V::Real(0.0));
                o.set("y", js::V::Real(0.0));
                o.set("z", js::V::Real(0.0));
                o.set("x1", js::V::Str("#H:p,v1,b1,Medium,s"));
                o.set("need", js::V::Str(""));
                o.set("apps", js::V::Arr());
                o.set("npcs", js::V::Arr());
                n.put_out(js::dumps(o, true));
            };
            put_frame(host, "h", 1);
            put_frame(cli, "c", 1);

            std::atomic<int> done_calls{0};
            std::string got_wid, got_buf;
            cli.set_sx_raw_want("5001", bh1, [&](const std::string &w, std::string data) {
                {
                    std::lock_guard<std::mutex> g(m_cb);
                    got_wid = w;
                    got_buf = std::move(data);
                }
                ++done_calls;
            });

            const DWORD t0 = GetTickCount();
            while (done_calls.load() == 0 && GetTickCount() - t0 < 5000)
                Sleep(10);

            const bool no_disk = !fs::exists(cd / "sx_in.pkg") && !fs::exists(cd / "sx_in.part") &&
                                 !fs::exists(cd / "sx_in.map") && !fs::exists(hd / "sx_req.txt") &&
                                 !fs::exists(hd / "sx_out.pkg");
            std::string snap_gw, snap_gb, snap_sw, snap_sb;
            {
                std::lock_guard<std::mutex> g(m_cb);
                snap_gw = got_wid;
                snap_gb = got_buf;
                snap_sw = seen_wid;
                snap_sb = seen_bh;
            }
            std::string msg =
                std::string(tag) + ": RAM SaveXfer delivered 20KB delta with base_hguid and 0 disk sx_* files";
            check(done_calls.load() == 1 && snap_gw == "5001" && snap_gb == expected && builder_calls.load() >= 1 &&
                      snap_sw == "5001" && snap_sb == bh1 && no_disk,
                  msg.c_str());

            const int calls_before_restart = builder_calls.load();
            cli.stop();
            cli.start(cc, [](const std::string &) {});
            put_frame(cli, "c", 2);
            Sleep(250);
            std::string rmsg =
                std::string(tag) + ": restarting cli after done triggers 0 extra on_done or builder_calls";
            check(done_calls.load() == 1 && builder_calls.load() == calls_before_restart, rmsg.c_str());

            cli.stop();
            host.stop();
        };
        run_ram_sx(1, "T16c_1v1");
        run_ram_sx(2, "T16c_hub");
    }
    // Save-transfer pacing: a routed VPN is WAN, a direct private link is LAN, and loss or resends mark it degraded.
    {
        proto::LinkMetrics vpn;
        vpn.lan_addr = true;
        vpn.rtt_ms = 70.0;
        vpn.rtt_min_ms = 65.0;
        check(!vpn.is_lan(), "vpn: routed private-address peer with a 65 ms floor is WAN");

        proto::LinkMetrics direct;
        direct.lan_addr = true;
        direct.rtt_ms = 3.0;
        direct.rtt_min_ms = 2.0;
        check(direct.is_lan(), "vpn: direct private-address peer with a 2 ms floor is LAN");

        proto::LinkMetrics lossy = direct;
        lossy.udp_loss_pct = 2.0;
        check(lossy.is_degraded(), "loss: 2% header loss marks the link degraded");
        check(proto::sx_pace(lossy, 256).rate_bps == 875.0 * 1024.0, "loss: degraded LAN halves the LAN rate");

        proto::LinkMetrics resent = direct;
        resent.sx_retry_win = 2;
        check(resent.is_degraded(), "loss: two resent chunks in a window mark the link degraded");
        proto::LinkMetrics clean = direct;
        clean.udp_loss_pct = 1.9;
        check(!clean.is_degraded(), "loss: under 2% loss and no resends is not degraded");

        // AIMD on a WAN path with an 80 ms floor: a clean window adds 32 KiB/s, a resent chunk cuts to 70%, the
        // floor holds and the ceiling is four times the configured 256 KiB/s.
        proto::LinkMetrics wan;
        wan.rtt_ms = 80.0;
        wan.rtt_min_ms = 80.0;
        proto::SxAimd aimd;
        aimd.on_window(wan, 256, 0, 1.0);
        check(std::fabs(aimd.rate_bps - 288.0 * 1024.0) < 1e-6, "aimd: first clean window seeds from the WAN rate");
        const double before_cut = aimd.rate_bps;
        aimd.on_window(wan, 256, 3, 2.0);
        check(std::fabs(aimd.rate_bps - before_cut * 0.7) < 1e-6, "aimd: a resent chunk cuts the rate to 70%");
        const double after_cut = aimd.rate_bps;
        aimd.on_window(wan, 256, 0, 3.0);
        check(std::fabs(aimd.rate_bps - (after_cut + 32.0 * 1024.0)) < 1e-6, "aimd: a clean window adds 32 KiB/s");
        for (int i = 0; i < 200; ++i)
            aimd.on_window(wan, 256, 0, 4.0 + i);
        check(std::fabs(aimd.rate_bps - 1024.0 * 1024.0) < 1e-6, "aimd: clean windows stop at the WAN ceiling");
        for (int i = 0; i < 50; ++i)
            aimd.on_window(wan, 256, 1, 300.0 + i);
        check(std::fabs(aimd.rate_bps - 16.0 * 1024.0) < 1e-6, "aimd: repeated resends stop at the 16 KiB/s floor");
        check(aimd.effective_rate(100000.0, true, 256) == aimd.rate_bps && aimd.effective_rate(1.0, true, 256) == 1.0,
              "aimd: LAN takes the lower of pool and AIMD");
        check(aimd.effective_rate(1.0, false, 256) == aimd.rate_bps, "aimd: WAN AIMD rate is not capped by the pool");
    }

    // Cache-hit acks are keyed by the client's hash, so one client's ack never answers another client's request.
    {
        const std::string hit = "S2SX1 id=5001 guid=g size=10 hash=00000000000000aa kh=-1 cid=- ap=0 hit=1\n";
        const std::string full = "S2SX1 id=5001 guid=g size=10 hash=00000000000000aa kh=-1 cid=- ap=0\nbody";
        std::string hit_hash, full_hash;
        check(proto::sx_pkg_hit_hash(hit, hit_hash) && hit_hash == "00000000000000aa",
              "hit: a cache-hit ack exposes the client's hash");
        check(!proto::sx_pkg_hit_hash(full, full_hash), "hit: a full package is not keyed as a cache-hit ack");
        check(proto::sx_hit_key("5001", hit_hash) != std::string("5001"),
              "hit: a cache-hit ack is keyed apart from the bare wid");
        check(proto::sx_hit_key("5001", "00000000000000bb") != proto::sx_hit_key("5001", hit_hash),
              "hit: two clients' acks for one wid get distinct keys");
        check(proto::sx_hit_key("5001", std::string()).empty(), "hit: a client without a cache has no hit key");
    }

    // T_HDR iw: 0 marks the peer loading, 1 restores in-world, and a header without the key counts as in-world.
    {
        proto::Assembler rx;
        std::string msg;
        js::V h = js::V::Object();
        h.set("sid", js::V::Str("iw-sid"));
        js::V h0 = h;
        h0.set("iw", js::V::Int(0));
        js::V h1 = h;
        h1.set("iw", js::V::Int(1));
        check(rx.feed(proto::pack(proto::T_HDR, h), 1.0, msg) == proto::Assembler::Err::none && rx.peer_in_world() &&
                  !rx.peer_loading(),
              "iw: a header without the key is in-world");
        check(rx.feed(proto::pack(proto::T_HDR, h0), 1.1, msg) == proto::Assembler::Err::none && rx.peer_loading() &&
                  !rx.peer_in_world(),
              "iw: iw=0 marks the peer loading");
        check(rx.feed(proto::pack(proto::T_HDR, h1), 1.2, msg) == proto::Assembler::Err::none && rx.peer_in_world() &&
                  !rx.peer_loading(),
              "iw: iw=1 restores in-world");
    }

    // mark_all_dirty re-queues every cached NPC row, so a receiver can re-emit the whole cache after a reset.
    {
        bin::StrInterner interner;
        bin::RecipientEncoder enc;
        bin::StrTable cli;
        bin::NpcBinDecoder dec;
        bin::NpcSnapshot snap;
        snap.host_ms = 100000;
        for (int32_t uid = 201; uid <= 203; ++uid)
        {
            bin::NpcState n;
            n.uid = uid;
            n.pid = 7;
            n.nm = "npc" + std::to_string(uid);
            n.x = 100 * uid;
            n.y = 50;
            n.hp = 100;
            n.fl = 1;
            n.sid = "Bandit_" + std::to_string(uid);
            snap.npcs.push_back(n);
        }
        std::vector<std::string> p0, p1, p2;
        enc.encode(snap, interner, 0, 0, 0, 1.0, p0, p1, p2);
        // Defs go in first so every NPC record resolves its sid; each lane is scanned for both kinds.
        for (const auto *lane : {&p0, &p1, &p2})
            for (const auto &dg : *lane)
            {
                uint8_t typ = 0;
                if (bin::is_bin_pkt(dg, typ) && typ == bin::kTypeStr)
                    cli.feed_defs(dg);
            }
        for (const auto *lane : {&p0, &p1, &p2})
            for (const auto &dg : *lane)
            {
                uint8_t typ = 0;
                if (bin::is_bin_pkt(dg, typ) && typ == bin::kTypeNpcB)
                    dec.feed(dg, cli, 1.0);
            }
        check(dec.npc_count() == 3, "mark_all_dirty: keyframe fills the NPC cache");
        bin::BinDeltaBatch drained;
        dec.extract_batch(drained);
        bin::BinDeltaBatch none;
        check(!dec.extract_batch(none) && dec.npc_count() == 3,
              "mark_all_dirty: a drained keyframe leaves nothing dirty");
        dec.mark_all_dirty();
        bin::BinDeltaBatch again;
        check(dec.extract_batch(again) && again.dirty_rows.size() == 3 && again.dirty_rows.count(202) == 1,
              "mark_all_dirty: every cached NPC row is queued for re-emit");
    }

    // Session ID validation, TTL-bounded retirement ring, and cross-peer bye guard.
    {
        auto make_hdr = [](const std::string &sid, int64_t f, double x = 1.0) {
            js::V h = js::V::Object();
            h.set("sid", js::V::Str(sid));
            h.set("f", js::V::Int(f));
            h.set("x", js::V::Real(x));
            return proto::pack(proto::T_HDR, h);
        };
        auto make_npc = [](const std::string &sid, int64_t f, const std::string &id) {
            js::V n = js::V::Object();
            n.set("id", js::V::Str(id));
            js::V o = js::V::Object();
            o.set("sid", js::V::Str(sid));
            o.set("f", js::V::Int(f));
            o.set("n", std::move(n));
            return proto::pack(proto::T_NPC, o);
        };
        auto make_bye = [](const std::string &sid) {
            js::V o = js::V::Object();
            if (!sid.empty())
                o.set("sid", js::V::Str(sid));
            return proto::pack(proto::T_BYE, o);
        };
        auto make_addr = [](uint16_t port) {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(port);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            return a;
        };

        // Assembler T_HDR sid shape & T_NPC gating.
        proto::Assembler asmb;
        std::string msg;
        {
            js::V h_nosid = js::V::Object();
            h_nosid.set("f", js::V::Int(1));
            check(asmb.feed(proto::pack(proto::T_HDR, h_nosid), 10.0, msg) == proto::Assembler::Err::corrupt,
                  "sid validation: T_HDR without sid is rejected as corrupt");

            js::V h_empty = js::V::Object();
            h_empty.set("sid", js::V::Str(""));
            h_empty.set("f", js::V::Int(1));
            check(asmb.feed(proto::pack(proto::T_HDR, h_empty), 10.0, msg) == proto::Assembler::Err::corrupt,
                  "sid validation: T_HDR with empty sid is rejected as corrupt");

            js::V h_long = js::V::Object();
            h_long.set("sid", js::V::Str(std::string(65, 'a')));
            h_long.set("f", js::V::Int(1));
            check(asmb.feed(proto::pack(proto::T_HDR, h_long), 10.0, msg) == proto::Assembler::Err::corrupt,
                  "sid validation: T_HDR with >64-byte sid is rejected as corrupt");

            js::V h_num = js::V::Object();
            h_num.set("sid", js::V::Int(42));
            h_num.set("f", js::V::Int(1));
            check(asmb.feed(proto::pack(proto::T_HDR, h_num), 10.0, msg) == proto::Assembler::Err::corrupt,
                  "sid validation: T_HDR with non-string sid is rejected as corrupt");
        }
        {
            const uint64_t stale0 = asmb.stale;
            check(asmb.feed(make_npc("sess-a", 1, "npc-pre"), 10.1, msg) == proto::Assembler::Err::none &&
                      asmb.npc_count() == 0 && asmb.stale == stale0 + 1,
                  "sid validation: T_NPC before first T_HDR is dropped as stale");
        }
        check(asmb.feed(make_hdr("sess-a", 1), 10.2, msg) == proto::Assembler::Err::none && asmb.hdr() != nullptr,
              "sid validation: valid T_HDR accepted");
        {
            const uint64_t stale0 = asmb.stale;
            check(asmb.feed(make_npc("sess-b", 1, "npc-other"), 10.3, msg) == proto::Assembler::Err::none &&
                      asmb.npc_count() == 0 && asmb.stale == stale0 + 1,
                  "sid validation: T_NPC with mismatched sid is dropped as stale");
            check(asmb.feed(make_npc("sess-a", 1, "npc-ok"), 10.4, msg) == proto::Assembler::Err::none &&
                      asmb.npc_count() == 1,
                  "sid validation: T_NPC with matching sid is accepted");
        }

        // Hub T_BYE retirement, cross-peer spoof guard, TTL expiry, ring eviction, and same-addr reconnect.
        {
            Config hcfg;
            hcfg.role = "host";
            hcfg.maxclients = 4;
            hcfg.dir = (d / "hub_retire").wstring();
            fs::create_directories(d / "hub_retire");
            Hub hub(hcfg);
            hub.send = [](const std::string &, const sockaddr_in &) { return true; };
            hub.say = [](const std::string &) {};
            hub.warn = [](const char *, const std::string &) {};
            hub.view_bye = [](int, const std::string &, bool) {};
            hub.publish = [](const Roster &) {};
            Stats hst;
            uint64_t tot = 0;

            const sockaddr_in a1 = make_addr(41001);
            const sockaddr_in a2 = make_addr(41002);
            hub.rx(make_hdr("hub-s1", 1), a1, 100.0, hst, tot);
            hub.rx(make_hdr("hub-s2", 1), a2, 100.1, hst, tot);
            check(hub.count() == 2, "hub bye retirement: both peers admitted");

            // Peer 1 sends T_BYE claiming peer 2's sid; hub must retire peer 1's own c[i].sid, NOT peer 2's sid.
            hub.rx(make_bye("hub-s2"), a1, 100.2, hst, tot);
            check(hub.count() == 1, "hub bye retirement: peer 1 dropped on T_BYE");

            // Delayed T_HDR with peer 1's retired sid must NOT re-admit and must NOT count as badpeer.
            const uint64_t bad0 = hst.badpeer;
            hub.rx(make_hdr("hub-s1", 2), a1, 101.0, hst, tot);
            check(hub.count() == 1 && hst.badpeer == bad0,
                  "hub bye retirement: delayed T_HDR with retired sid does not re-admit or bump badpeer");

            // Peer 2's sid was NOT retired by peer 1's spoofed T_BYE payload.
            hub.rx(make_hdr("hub-s2", 2, 99.0), a2, 101.1, hst, tot);
            const bool p2_updated =
                hub.c[1].used && hub.c[1].asmb.hdr() != nullptr && hub.c[1].asmb.hdr()->get("x")->num() == 99.0;
            check(p2_updated, "hub bye retirement: spoofed T_BYE payload cannot retire another peer's sid");

            // Reconnect same address a1 with new sid; delayed T_HDR/T_NPC carrying retired hub-s1 must be dropped.
            hub.rx(make_hdr("hub-s1-new", 1, 55.0), a1, 102.0, hst, tot);
            check(hub.count() == 2 && hub.c[0].used && hub.c[0].sid == "hub-s1-new",
                  "hub bye retirement: fresh sid from same address re-admits cleanly");
            const uint64_t stale_before = hub.c[0].asmb.stale;
            hub.rx(make_hdr("hub-s1", 99, 123.0), a1, 102.1, hst, tot);
            hub.rx(make_npc("hub-s1", 99, "late-npc"), a1, 102.2, hst, tot);
            const bool kept_new = hub.c[0].asmb.hdr() != nullptr && hub.c[0].asmb.hdr()->get("x")->num() == 55.0 &&
                                  hub.c[0].asmb.npc_count() == 0 && hub.c[0].asmb.stale == stale_before + 2;
            check(kept_new, "hub bye retirement: delayed retired T_HDR/T_NPC on reused address are dropped as stale");

            // Drop peer 1 again and verify 120 s TTL expiry allows hub-s1 after >= 120 s.
            hub.rx(make_bye(""), a1, 103.0, hst, tot);
            hub.rx(make_hdr("hub-s1", 3), a1, 221.0, hst, tot);
            check(hub.count() == 2 && hub.c[0].used && hub.c[0].sid == "hub-s1",
                  "hub bye retirement: retired sid expires after 120 s TTL");

            // Flood 100 distinct sessions + T_BYE: 64-slot ring evicts oldest without locking out active peer 2.
            const sockaddr_in a3 = make_addr(41003);
            double tf = 300.0;
            for (int k = 0; k < 100; ++k)
            {
                const std::string fsid = "flood-" + std::to_string(k);
                hub.rx(make_hdr(fsid, 1), a3, tf, hst, tot);
                hub.rx(make_bye(fsid), a3, tf + 0.01, hst, tot);
                tf += 0.02;
            }
            // Oldest (flood-0) was evicted from the 64-slot ring; newest (flood-99) is still retired.
            hub.rx(make_hdr("flood-99", 2), a3, tf + 0.1, hst, tot);
            const bool newest_blocked = hub.count() == 2;
            hub.rx(make_hdr("flood-0", 2), a3, tf + 0.2, hst, tot);
            const bool oldest_evicted = hub.count() == 3;
            check(newest_blocked && oldest_evicted,
                  "hub bye retirement: 64-slot ring retains recent retired sids and evicts oldest");
        }

        // Live 1v1 T_BYE with empty sid falls back to peer_sid and retires it while clearing has_hdr_.
        {
            auto pick_port_local = []() -> int {
                SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                a.sin_port = 0;
                bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
                int al = sizeof(a);
                getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
                int p = ntohs(a.sin_port);
                closesocket(s);
                return p;
            };
            const int rxp = pick_port_local(), txp = pick_port_local();
            fs::path rxd = d / "live_bye_rx";
            fs::create_directories(rxd);
            Config rxc;
            rxc.role = "host";
            rxc.maxclients = 1;
            rxc.listen = rxp;
            rxc.peer_host = "127.0.0.1";
            rxc.peer_port = txp;
            rxc.dir = rxd.wstring();
            rxc.loop_ms = 5;
            rxc.local_only = true;
            Net rxnet;
            rxnet.start(rxc, [](const std::string &) {});

            SOCKET txs = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in tx_bind = make_addr((uint16_t)txp);
            bind(txs, reinterpret_cast<sockaddr *>(&tx_bind), sizeof(tx_bind));
            sockaddr_in rx_dst = make_addr((uint16_t)rxp);
            auto send_dg = [&](const std::string &dg) {
                sendto(txs, dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&rx_dst), sizeof(rx_dst));
            };
            uint64_t rx_seq = 0;
            auto wait_in = [&](std::string &out, int ms) -> bool {
                for (int k = 0; k < ms / 5; ++k)
                {
                    if (rxnet.take_in(out, rx_seq))
                        return true;
                    Sleep(5);
                }
                return false;
            };

            // The receiver binds on its own thread: resend the first header until it is taken, so a slow start
            // does not drop it and leave the delayed header below as the first one.
            std::string got;
            bool init_ok = false;
            for (int k = 0; k < 120 && !init_ok; ++k)
            {
                send_dg(make_hdr("live-s1", 1, 11.0));
                init_ok = wait_in(got, 25);
            }
            check(init_ok && got.find("\"live-s1\"") != std::string::npos,
                  "1v1 bye retirement: initial T_HDR received");
            // Send T_BYE with empty sid; must retire peer_sid ("live-s1") and clear has_hdr_.
            send_dg(make_bye(""));
            Sleep(30);
            got.clear();
            rxnet.take_in(got, rx_seq);
            send_dg(make_hdr("live-s1", 2, 22.0));
            Sleep(40);
            got.clear();
            const bool late_revived = rxnet.take_in(got, rx_seq);
            check(!late_revived, "1v1 bye retirement: delayed T_HDR with retired peer_sid does not revive session");
            send_dg(make_hdr("live-s2", 1, 33.0));
            got.clear();
            check(wait_in(got, 300) && got.find("\"live-s2\"") != std::string::npos,
                  "1v1 bye retirement: fresh sid accepted after retirement");

            closesocket(txs);
            rxnet.stop();
        }
    }

    // Strict whole-packet atomic T_ROSTER validation in CRx.
    {
        int publish_n = 0;
        Roster cur;
        CRx crx;
        crx.say = [](const std::string &) {};
        crx.warn = [](const char *, const std::string &) {};
        crx.view_bye = [](int, const std::string &, bool) {};
        crx.publish = [&](const Roster &r) {
            ++publish_n;
            cur = r;
        };
        crx.roster = [&] { return cur; };
        crx.put_view = [](int, std::string, double) {};
        Stats st;

        auto peer_obj = [](int64_t pid, const std::string &sid, const std::string &st_s) {
            js::V e = js::V::Object();
            e.set("pid", js::V::Int(pid));
            e.set("sid", js::V::Str(sid));
            e.set("st", js::V::Str(st_s));
            return e;
        };
        auto base_roster = [&]() {
            js::V r = js::V::Object();
            r.set("you", js::V::Int(1));
            r.set("max", js::V::Int(3));
            r.set("w", js::V::Str("4,3"));
            js::V ps = js::V::Arr();
            ps.a.push_back(peer_obj(1, "s1", "up"));
            ps.a.push_back(peer_obj(2, "s2", "up"));
            ps.a.push_back(peer_obj(3, "", "silent"));
            r.set("peers", std::move(ps));
            return r;
        };

        crx.rx(proto::pack(proto::T_ROSTER, base_roster()), proto::T_ROSTER, 10.0, st);
        check(crx.you == 1 && crx.max == 3 && crx.roster_rx == 1 && publish_n == 1 && st.badpeer == 0,
              "roster atomic validation: valid roster with empty sxw-first sid accepted");

        js::V pe = js::V::Object();
        pe.set("pid", js::V::Int(2));
        pe.set("sid", js::V::Str("s2"));
        pe.set("f", js::V::Int(1));
        crx.rx(proto::pack(proto::T_PEER, pe), proto::T_PEER, 10.1, st);
        check(crx.cv[1].pid == 2 && crx.cv[1].sid == "s2",
              "roster atomic validation: peer view populated before malformed rosters");

        auto expect_reject = [&](const js::V &bad_obj, const char *label) {
            const uint64_t bp0 = st.badpeer;
            crx.rx(proto::pack(proto::T_ROSTER, bad_obj), proto::T_ROSTER, 10.2, st);
            const bool ok = st.badpeer == bp0 + 1 && crx.you == 1 && crx.max == 3 && crx.cv[1].pid == 2 &&
                            crx.cv[1].sid == "s2" && crx.roster_rx == 1 && publish_n == 1;
            check(ok, label);
        };

        {
            js::V r = base_roster();
            r.set("max", js::V::Int(0));
            expect_reject(r, "roster atomic validation: max=0 rejected without clamping");
        }
        {
            js::V r = base_roster();
            r.set("max", js::V::Int(proto::MAXV + 1));
            expect_reject(r, "roster atomic validation: max>MAXV rejected without clamping");
        }
        {
            js::V r = base_roster();
            r.set("you", js::V::Int(0));
            expect_reject(r, "roster atomic validation: you=0 rejected");
        }
        {
            js::V r = base_roster();
            r.set("you", js::V::Int(4));
            expect_reject(r, "roster atomic validation: you>max rejected");
        }
        {
            js::V r = base_roster();
            r.get("peers")->a.push_back(peer_obj(4, "s4", "up"));
            expect_reject(r, "roster atomic validation: peers.size()>max rejected");
        }
        {
            js::V r = base_roster();
            r.get("peers")->a[2] = peer_obj(2, "s2dup", "up");
            expect_reject(r, "roster atomic validation: duplicate pid in peers rejected");
        }
        {
            js::V r = base_roster();
            r.get("peers")->a[2] = peer_obj(0, "s0", "up");
            expect_reject(r, "roster atomic validation: pid=0 in peers rejected");
        }
        {
            js::V r = base_roster();
            r.get("peers")->a[2] = peer_obj(3, std::string(65, 'x'), "up");
            expect_reject(r, "roster atomic validation: peer sid>64 rejected");
        }
        {
            js::V r = base_roster();
            r.get("peers")->a[2] = peer_obj(3, "s3", "bogus");
            expect_reject(r, "roster atomic validation: invalid peer st rejected");
        }
        {
            js::V r = base_roster();
            r.set("w", js::V::Str(std::string(129, 'w')));
            expect_reject(r, "roster atomic validation: world>128 rejected");
        }
        {
            js::V r = base_roster();
            r.get("peers")->a[2] = js::V::Int(99);
            expect_reject(r, "roster atomic validation: non-object entry in peers rejected");
        }
        {
            js::V r = base_roster();
            r.pop("peers", nullptr);
            expect_reject(r, "roster atomic validation: missing peers array rejected");
        }
    }

    // Bounded UDP RX drain fairness and loopback source check + post-auth fragment latch.
    {
        auto pick_port_local = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        auto make_hdr = [](const std::string &sid, int64_t f, double x = 1.0) {
            js::V h = js::V::Object();
            h.set("sid", js::V::Str(sid));
            h.set("f", js::V::Int(f));
            h.set("x", js::V::Real(x));
            return proto::pack(proto::T_HDR, h);
        };
        auto bind_loop = [](int port) {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons((uint16_t)port);
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            return s;
        };

        // Drain fairness: slow 250 ms loop_ms + 360-packet burst + trailing valid T_HDR must land in < 100 ms.
        {
            const int rxp = pick_port_local(), txp = pick_port_local();
            fs::path rxd = d / "rx_cap_fair";
            fs::create_directories(rxd);
            Config rxc;
            rxc.role = "host";
            rxc.maxclients = 1;
            rxc.listen = rxp;
            rxc.peer_host = "127.0.0.1";
            rxc.peer_port = txp;
            rxc.dir = rxd.wstring();
            rxc.loop_ms = 250;
            rxc.local_only = true;
            Net rxnet;
            rxnet.start(rxc, [](const std::string &) {});

            SOCKET txs = bind_loop(txp);
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            dst.sin_port = htons((uint16_t)rxp);
            // The receiver binds on its own thread: resend the first header until it is taken.
            const std::string init_hdr = make_hdr("cap-s", 1, 1.0);
            std::string got;
            uint64_t rx_seq = 0;
            bool init_ok = false;
            for (int k = 0; k < 600 && !init_ok; ++k)
            {
                if (k % 5 == 0)
                    sendto(txs, init_hdr.data(), (int)init_hdr.size(), 0, reinterpret_cast<sockaddr *>(&dst),
                           sizeof(dst));
                if (rxnet.take_in(got, rx_seq))
                    init_ok = true;
                else
                    Sleep(5);
            }
            check(init_ok, "bounded udp drain: initial header received");

            Sleep(20);                                            // Let receiver enter its 250 ms wait.
            const std::string filler = make_hdr("cap-s", 0, 0.0); // Stale f=0, fast drop.
            const std::string tail = make_hdr("cap-s", 2, 777.0);
            const double t0 = clock_s();
            for (int k = 0; k < 360; ++k)
                sendto(txs, filler.data(), (int)filler.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
            sendto(txs, tail.data(), (int)tail.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));

            bool tail_ok = false;
            double dt_ms = 999.0;
            for (int k = 0; k < 100; ++k)
            {
                if (rxnet.take_in(got, rx_seq) && got.find("777") != std::string::npos)
                {
                    dt_ms = (clock_s() - t0) * 1000.0;
                    tail_ok = true;
                    break;
                }
                Sleep(2);
            }
            check(tail_ok && dt_ms < 100.0,
                  "bounded udp drain: >256 burst drains trailing valid packet without 250 ms FD_READ stall");
            check(s2r::net_loop_wait_ms(10.25, 10.0, true) == 0.0 &&
                      std::fabs(s2r::net_loop_wait_ms(10.25, 10.0, false) - 250.0) < 1e-6,
                  "bounded udp drain: rx_capped forces zero wait while uncapped preserves deadline");

            closesocket(txs);
            rxnet.stop();
        }

        // Loopback 1v1 source check: spoofed loopback port dropped before frag_rx and assembler.
        {
            const int rxp = pick_port_local(), txp = pick_port_local(), spoofp = pick_port_local();
            fs::path rxd = d / "loop_spoof";
            fs::create_directories(rxd);
            Config rxc;
            rxc.role = "host";
            rxc.maxclients = 1;
            rxc.listen = rxp;
            rxc.peer_host = "127.0.0.1";
            rxc.peer_port = txp;
            rxc.dir = rxd.wstring();
            rxc.loop_ms = 5;
            rxc.local_only = true;
            Net rxnet;
            rxnet.start(rxc, [](const std::string &) {});

            SOCKET spoofs = bind_loop(spoofp);
            SOCKET reals = bind_loop(txp);
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            dst.sin_port = htons((uint16_t)rxp);
            Sleep(30);

            const std::string sp_hdr = make_hdr("spoof-sid", 1, 66.0);
            sendto(spoofs, sp_hdr.data(), (int)sp_hdr.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
            // Also send fragmented packet from spoofed loopback port.
            uint32_t fseq = 1;
            std::string big_pad(1600, 'z');
            js::V fh = js::V::Object();
            fh.set("sid", js::V::Str("spoof-frag"));
            fh.set("f", js::V::Int(2));
            fh.set("pad", js::V::Str(big_pad));
            const std::string fraw = proto::pack(proto::T_HDR, fh);
            proto::send_maybe_frag(fraw, true, fseq, nullptr, nullptr, [&](const std::string &dg) {
                sendto(spoofs, dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
                return true;
            });
            Sleep(50);

            std::string got;
            uint64_t rx_seq = 0;
            const Stats st_after_spoof = rxnet.stats();
            check(!rxnet.take_in(got, rx_seq) && st_after_spoof.tot_recv == 0 && st_after_spoof.frag_rx_ok == 0,
                  "1v1 peer source check: spoofed loopback port dropped before frag_rx and assembler");

            const std::string ok_hdr = make_hdr("real-sid", 1, 88.0);
            sendto(reals, ok_hdr.data(), (int)ok_hdr.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
            bool real_ok = false;
            for (int k = 0; k < 60 && !real_ok; ++k)
            {
                if (rxnet.take_in(got, rx_seq) && got.find("\"real-sid\"") != std::string::npos)
                    real_ok = true;
                else
                    Sleep(5);
            }
            check(real_ok, "1v1 peer source check: matching loopback peer port accepted");

            closesocket(spoofs);
            closesocket(reals);
            rxnet.stop();
        }

        // Pure helper unit checks: WAN same-IP port rebind allowed, different IP rejected, loopback port enforced.
        {
            auto mk_ip = [](uint32_t ip_hbo, uint16_t port) {
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_addr.s_addr = htonl(ip_hbo);
                a.sin_port = htons(port);
                return a;
            };
            const sockaddr_in wan_peer = mk_ip(0xCB00710Au, 7778);
            const sockaddr_in wan_rebind = mk_ip(0xCB00710Au, 49152);
            const sockaddr_in wan_other = mk_ip(0xCB00710Bu, 7778);
            const sockaddr_in loop_peer = mk_ip(0x7F000001u, 7778);
            const sockaddr_in loop_other_port = mk_ip(0x7F000001u, 7779);
            check(!s2r::accept_1v1_peer_src(wan_peer, wan_peer, false),
                  "1v1 peer source check: unresolved peer rejects all sources");
            check(s2r::accept_1v1_peer_src(wan_rebind, wan_peer, true),
                  "1v1 peer source check: non-loopback same-IP port rebind allowed");
            check(!s2r::accept_1v1_peer_src(wan_other, wan_peer, true),
                  "1v1 peer source check: different source IP rejected");
            check(s2r::accept_1v1_peer_src(loop_peer, loop_peer, true),
                  "1v1 peer source check: loopback exact IP+port allowed");
            check(!s2r::accept_1v1_peer_src(loop_other_port, loop_peer, true),
                  "1v1 peer source check: loopback mismatched port rejected");
        }

        // Unauthenticated fragment under WireGate must not advance last_rx/rx_max_b or deliver payload.
        {
            const int rxp = pick_port_local(), txp = pick_port_local();
            fs::path rxd = d / "unauth_frag";
            fs::create_directories(rxd);
            Config rxc;
            rxc.role = "host";
            rxc.maxclients = 1;
            rxc.listen = rxp;
            rxc.peer_host = "127.0.0.1";
            rxc.peer_port = txp;
            rxc.dir = rxd.wstring();
            rxc.loop_ms = 5;
            rxc.local_only = true;
            rxc.wire_ver = "wire-gate-test";
            Net rxnet;
            rxnet.start(rxc, [](const std::string &) {});

            SOCKET txs = bind_loop(txp);
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            dst.sin_port = htons((uint16_t)rxp);
            Sleep(30);

            uint32_t fseq = 1;
            js::V fh = js::V::Object();
            fh.set("sid", js::V::Str("unauth-frag"));
            fh.set("f", js::V::Int(1));
            fh.set("pad", js::V::Str(std::string(1600, 'q')));
            const std::string fraw = proto::pack(proto::T_HDR, fh);
            proto::send_maybe_frag(fraw, true, fseq, nullptr, nullptr, [&](const std::string &dg) {
                sendto(txs, dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
                return true;
            });
            Sleep(50);

            const Stats st_unauth = rxnet.stats();
            std::string got;
            uint64_t rx_seq = 0;
            check(!rxnet.take_in(got, rx_seq) && st_unauth.tot_recv == 0 && st_unauth.rxmax == 0 &&
                      st_unauth.last_rx < 0 && !st_unauth.wire_hello_ok,
                  "1v1 fragment gate: unauthenticated fragment does not advance rxmax, last_rx, or deliver payload");

            closesocket(txs);
            rxnet.stop();
        }
    }

    // Bounded WAN simulator min-heap and arrival-stamped pose RX ring (1v1 + 3P Hub/T_PEER).
    {
        auto pick_port_local = []() -> int {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            int al = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &al);
            int p = ntohs(a.sin_port);
            closesocket(s);
            return p;
        };
        auto make_pose_hdr = [](const std::string &sid, int64_t f, double t, double x, double y, double z) {
            js::V h = js::V::Object();
            h.set("sid", js::V::Str(sid));
            h.set("f", js::V::Int(f));
            h.set("t", js::V::Real(t));
            h.set("x", js::V::Real(x));
            h.set("y", js::V::Real(y));
            h.set("z", js::V::Real(z));
            h.set("vx", js::V::Real(120.0));
            h.set("vy", js::V::Real(-40.0));
            h.set("yaw", js::V::Real(45.0));
            h.set("pt", js::V::Real(-5.0));
            return proto::pack(proto::T_HDR, h);
        };
        auto bind_loop = [](int port) {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons((uint16_t)port);
            bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
            return s;
        };

        // WanSimQueue unit tests: FIFO clamp, reorder=1 out-of-order, 0-byte datagram, 4096 cap.
        {
            s2r::WanSimQueue q;
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons(12345);
            // reorder=false: second packet with smaller jitter still clamps >= first release_at (FIFO).
            check(q.push(10.0, 0.05, 0.10, false, 1.0, a, "first"), "wan sim: push first FIFO packet");
            check(q.push(10.0, 0.05, 0.10, false, 0.0, a, "second"), "wan sim: push second FIFO packet");
            s2r::WanSimQueue::HeldDg h1, h2;
            check(q.pop_due(10.20, h1) && q.pop_due(10.20, h2) && h1.data == "first" && h2.data == "second" &&
                      h2.release_at >= h1.release_at,
                  "wan sim: reorder=0 clamps release_at monotonically and preserves FIFO order");

            // reorder=true: second packet with smaller jitter releases before first.
            q.clear();
            check(q.push(10.0, 0.05, 0.10, true, 1.0, a, "slow"), "wan sim: push slow reorder packet");
            check(q.push(10.0, 0.05, 0.10, true, 0.0, a, "fast"), "wan sim: push fast reorder packet");
            check(std::fabs(q.next_at() - 10.05) < 1e-6, "wan sim: next_at exposes earliest min-heap deadline");
            check(q.pop_due(10.06, h1) && h1.data == "fast" && !q.pop_due(10.06, h2),
                  "wan sim: reorder=1 releases earlier jittered packet ahead of later packet");
            check(q.pop_due(10.20, h2) && h2.data == "slow", "wan sim: remaining delayed packet releases on time");

            // 0-byte datagram round-trips cleanly.
            q.clear();
            check(q.push(10.0, 0.01, 0.0, false, 0.0, a, std::string_view{}) && q.pop_due(10.02, h1) && h1.data.empty(),
                  "wan sim: 0-byte datagram queued and released cleanly");

            // 4096 cap rejects 4097th datagram.
            q.clear();
            bool all_pushed = true;
            for (size_t k = 0; k < s2r::WanSimQueue::kMaxHeld; ++k)
                all_pushed &= q.push(10.0, 0.05, 0.0, false, 0.0, a, "x");
            check(all_pushed && q.size() == s2r::WanSimQueue::kMaxHeld && !q.push(10.0, 0.05, 0.0, false, 0.0, a, "y"),
                  "wan sim: min-heap enforces 4096 cap and drops overflow");
        }

        // Live 1v1 UDP: WAN sim delay wakes before slow 250 ms loop_ms, pose_ring stamps nola::diag::now() after
        // release, and retired T_HDR does NOT push to pose_ring.
        {
            const int rxp = pick_port_local(), txp = pick_port_local();
            fs::path rxd = d / "pose_1v1_sim";
            fs::create_directories(rxd);
            Config rxc;
            rxc.role = "host";
            rxc.maxclients = 1;
            rxc.listen = rxp;
            rxc.peer_host = "127.0.0.1";
            rxc.peer_port = txp;
            rxc.dir = rxd.wstring();
            rxc.loop_ms = 250;
            rxc.local_only = true;
            rxc.delay_ms = 35.0;
            rxc.jitter_ms = 0.0;
            Net rxnet;
            rxnet.start(rxc, [](const std::string &) {});

            SOCKET txs = bind_loop(txp);
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            dst.sin_port = htons((uint16_t)rxp);
            Sleep(30);

            const double t_diag0 = nola::diag::now();
            const double t_qpc0 = clock_s();
            const std::string dg1 = make_pose_hdr("pose-s1", 1, 100.5, 111.0, 222.0, 333.0);
            sendto(txs, dg1.data(), (int)dg1.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));

            s2r::PoseStamp ps[16];
            size_t got_n = 0;
            double dt_ms = 999.0;
            for (int k = 0; k < 120 && got_n == 0; ++k)
            {
                got_n = rxnet.drain_poses(0, ps, 16);
                if (got_n > 0)
                    dt_ms = (clock_s() - t_qpc0) * 1000.0;
                else
                    Sleep(2);
            }
            const double t_diag1 = nola::diag::now();
            check(got_n == 1 && ps[0].has_pos && ps[0].f == 1 && std::fabs(ps[0].t - 100.5) < 1e-6 &&
                      ps[0].x == 111.0 && ps[0].y == 222.0 && ps[0].z == 333.0 &&
                      ps[0].sid_hash == s2r::sid_hash_xxh64("pose-s1"),
                  "pose ring 1v1: accepted T_HDR pushes exact pose fields into view 0 ring");
            check(got_n == 1 && ps[0].at_s >= t_diag0 + 0.025 && ps[0].at_s <= t_diag1 + 0.05 && dt_ms >= 25.0 &&
                      dt_ms < 160.0,
                  "pose ring + wan sim: at_s uses nola::diag::now() stamped after 35 ms delay and wakes before 250 ms "
                  "tick");

            // Send T_BYE then delayed retired T_HDR: pose_ring must stay empty.
            js::V bo = js::V::Object();
            bo.set("sid", js::V::Str("pose-s1"));
            const std::string bye_dg = proto::pack(proto::T_BYE, bo);
            sendto(txs, bye_dg.data(), (int)bye_dg.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
            Sleep(70);
            const std::string dg_ret = make_pose_hdr("pose-s1", 2, 101.0, 999.0, 0.0, 0.0);
            sendto(txs, dg_ret.data(), (int)dg_ret.size(), 0, reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
            Sleep(70);
            check(rxnet.drain_poses(0, ps, 16) == 0,
                  "pose ring 1v1: retired T_HDR after T_BYE does not push into pose_ring");

            closesocket(txs);
            rxnet.stop();
        }

        // Live 3P Hub + 2 clients: host receives client T_HDR poses, and client 1 receives client 2 T_PEER pose in
        // view 1.
        {
            const int hp = pick_port_local(), cp1 = pick_port_local(), cp2 = pick_port_local();
            fs::path hd = d / "pose_3p_h", c1d = d / "pose_3p_c1", c2d = d / "pose_3p_c2";
            fs::create_directories(hd);
            fs::create_directories(c1d);
            fs::create_directories(c2d);

            Config hc;
            hc.role = "host";
            hc.maxclients = 4;
            hc.listen = hp;
            hc.peer_host = "127.0.0.1";
            hc.peer_port = cp1;
            hc.dir = hd.wstring();
            hc.loop_ms = 5;
            hc.local_only = true;
            hc.peer_gap = 0.0;

            Config cc1 = hc;
            cc1.role = "client";
            cc1.maxclients = 1;
            cc1.listen = cp1;
            cc1.peer_port = hp;
            cc1.dir = c1d.wstring();

            Config cc2 = cc1;
            cc2.listen = cp2;
            cc2.dir = c2d.wstring();

            Net host, c1, c2;
            host.start(hc, [](const std::string &) {});
            c1.start(cc1, [](const std::string &) {});
            c2.start(cc2, [](const std::string &) {});
            Sleep(30);

            auto snap_json = [](const std::string &sid, int f, double t, double x) {
                return "{\"v\":2,\"sid\":\"" + sid + "\",\"f\":" + std::to_string(f) + ",\"t\":" + std::to_string(t) +
                       ",\"x\":" + std::to_string(x) +
                       ",\"y\":50.0,\"z\":10.0,\"vx\":10.0,\"vy\":0.0,\"yaw\":0.0,\"pt\":0.0,\"x1\":\"\",\"apps\":[],"
                       "\"npcs\":[]}";
            };

            const double t_diag0 = nola::diag::now();
            bool got_peer_pose = false;
            bool got_host_pose = false;
            s2r::PoseStamp peer_ps{};
            for (int iter = 1; iter <= 40 && (!got_peer_pose || !got_host_pose); ++iter)
            {
                host.put_out(snap_json("h3p", iter, 10.0 + iter * 0.05, 10.0 * iter));
                c1.put_out(snap_json("c1-3p", iter, 20.0 + iter * 0.05, 200.0 + iter));
                c2.put_out(snap_json("c2-3p", iter, 30.0 + iter * 0.05, 500.0 + iter));
                Sleep(15);
                s2r::PoseStamp buf[16];
                if (!got_host_pose && host.drain_poses(0, buf, 16) > 0)
                    got_host_pose = true;
                size_t n1 = c1.drain_poses(1, buf, 16);
                if (n1 > 0)
                {
                    peer_ps = buf[n1 - 1];
                    if (peer_ps.sid_hash == s2r::sid_hash_xxh64("c2-3p"))
                        got_peer_pose = true;
                }
            }
            const double t_diag1 = nola::diag::now();
            check(got_host_pose, "pose ring 3P: hub receives client T_HDR into host pose_ring");
            check(got_peer_pose && peer_ps.x >= 501.0 && peer_ps.at_s >= t_diag0 - 0.05 &&
                      peer_ps.at_s <= t_diag1 + 0.05,
                  "pose ring 3P: client CRx pushes T_PEER into view 1 ring with nola::diag::now() timestamp");

            c2.stop();
            c1.stop();
            host.stop();
        }
    }

    fs::remove_all(d, ec);
    std::printf("%s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
