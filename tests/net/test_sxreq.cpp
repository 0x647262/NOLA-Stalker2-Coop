#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "s2r_net.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace s2r;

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

        // T5b: Live rollback to netbin=0 -> ASCII NN parity with no p1 marker
        host.set_netbin(false);
        Sleep(20);
        std::string ascii_x1 = "#H:host,v37,b205,Medium,hst1#NN:t555099;r12000;h4;"
                               "2001,1,99901,100,200,0,90,0,0,1,10000,abcd1234,2,0,0,0,0,0,0,0,Legacy_Npc";
        send_host_frame(2, 3.0, ascii_x1);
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
        send_host_frame(3, 4.0, re_x1);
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
        send_host_frame(4, 5.0, f4_x1);
        // Wait for Client network thread to receive & render Frame 4 WITHOUT calling client.take_in()!
        Sleep(50);
        // Now send Frame 5 (T_HDR only, NO #NN:/#NL:) BEFORE game thread calls client.take_in()!
        send_host_frame(5, 5.05, "#H:host,v37,b205,Medium,hst1#SH:hdr_only_f5");
        // Wait for Client network thread to receive Frame 5 T_HDR and update in_text!
        Sleep(50);

        bool got_merged_f5 = false;
        t0 = clock_s();
        while (clock_s() - t0 < 2.0)
        {
            std::string tmp;
            if (client.take_in(tmp, seq))
            {
                if (tmp.find("#SH:hdr_only_f5") != std::string::npos && tmp.find("#NN:p1;") != std::string::npos &&
                    tmp.find("Survive_Npc") != std::string::npos && tmp.find(";b3001,77,") != std::string::npos &&
                    tmp.find("#NL:3001=Look:/Game/T5d_Suit") != std::string::npos)
                {
                    got_merged_f5 = true;
                    break;
                }
            }
            Sleep(5);
        }
        check(got_merged_f5,
              "T5d: unread T_NPCB #NN:/#NL: (NPC+bullet+look) survives subsequent T_HDR overwrite until take_in()");

        // Send Frame 6 (T_HDR only): already-consumed Frame 4 deltas MUST NOT re-emit!
        send_host_frame(6, 5.10, "#H:host,v37,b205,Medium,hst1#SH:hdr_only_f6");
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
    fs::remove_all(d, ec);
    std::printf("%s (%d failed)\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
