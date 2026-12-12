#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>

#include "s2r_net.h"

#include <cstdio>

static int fails = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++fails;
}

using namespace s2r;
using proto::LinkMetrics;
using proto::SxPace;

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    // A direct LAN whose app-level RTT reads 80 ms under load is still LAN speed while its RTT floor is LAN-like.
    LinkMetrics lan;
    lan.lan_addr = true;
    lan.rtt_ms = 80.0;
    lan.rtt_min_ms = 12.0;
    check(lan.is_lan(), "unrouted peer with a LAN-like RTT floor is LAN");
    LinkMetrics vpn = lan;
    vpn.rtt_min_ms = 80.0;
    check(!vpn.is_lan(), "routed VPN on a private address with an 80 ms floor is WAN");
    const SxPace lanPace = proto::sx_pace(lan, 256);
    check(lanPace.rate_bps >= 1000.0 * 1024.0, "LAN rate reaches ~1 MB/s");
    check(lanPace.burst_b >= 64.0 * 1024.0, "LAN burst covers a slow tick");
    // The bucket must still be able to deliver the target on a 10 Hz loop.
    check(lanPace.burst_b * 10.0 >= 500.0 * 1024.0, "10 Hz drain sustains at least 500 KB/s");

    // Same 80 ms reading without an address hint and without a low floor is WAN.
    LinkMetrics wan;
    wan.rtt_ms = 80.0;
    wan.rtt_min_ms = 78.0;
    check(!wan.is_lan(), "routed path with 80 ms floor is WAN");
    const SxPace wanPace = proto::sx_pace(wan, 256);
    check(wanPace.rate_bps == 256.0 * 1024.0, "WAN keeps the configured rate");
    check(wanPace.burst_b >= 48.0 * 1024.0 && wanPace.burst_b <= 128.0 * 1024.0, "WAN burst stays bounded");

    // Without an address hint only a 12 ms RTT floor is LAN: a 30 ms floor is a routed path.
    LinkMetrics floored;
    floored.rtt_ms = 95.0;
    floored.rtt_min_ms = 10.0;
    check(floored.is_lan(), "a 10 ms RTT floor marks a LAN without an address hint");
    LinkMetrics hintless30;
    hintless30.rtt_ms = 40.0;
    hintless30.rtt_min_ms = 30.0;
    check(!hintless30.is_lan(), "a 30 ms RTT floor without an address hint is WAN");

    // A public or proxied peer with a 30 ms floor is WAN; an 18 ms Wi-Fi peer on a private address is LAN and a
    // 25 ms peer on the same address is a routed VPN.
    LinkMetrics pub;
    pub.rtt_ms = 30.0;
    pub.rtt_min_ms = 30.0;
    check(!pub.is_lan(), "a public-address peer with a 30 ms floor is WAN");
    LinkMetrics proxied = pub;
    proxied.proxy_active = true;
    check(!proxied.is_lan(), "a proxied peer with a 30 ms floor is WAN");
    LinkMetrics wifi;
    wifi.lan_addr = true;
    wifi.rtt_ms = 20.0;
    wifi.rtt_min_ms = 18.0;
    check(wifi.is_lan(), "an 18 ms Wi-Fi peer on a private address is LAN");
    LinkMetrics vpn25 = wifi;
    vpn25.rtt_ms = 25.0;
    vpn25.rtt_min_ms = 25.0;
    check(!vpn25.is_lan(), "a 25 ms peer on a private address is WAN");
    // Loss does not widen the direct private limit: a 30 ms floor stays WAN under a weak quality signal.
    LinkMetrics lossyPriv = wifi;
    lossyPriv.rtt_ms = 30.0;
    lossyPriv.rtt_min_ms = 30.0;
    lossyPriv.quality_min = 0.5f;
    check(!lossyPriv.is_lan(), "a 30 ms private-address floor is WAN even under quality loss");

    // WAN AIMD probes past the configured rate up to four times it; the ceiling is split across active WAN peers.
    proto::SxAimd probe;
    for (int i = 0; i < 200; ++i)
        probe.on_window(wan, 256, 0, 1.0 + i);
    check(probe.effective_rate(wanPace.rate_bps, false, 256) > 256.0 * 1024.0,
          "WAN AIMD probes above the 1x configured rate");
    check(probe.effective_rate(wanPace.rate_bps, false, 256) == 1024.0 * 1024.0,
          "WAN AIMD probe stops at 4x the configured rate");
    check(probe.effective_rate(wanPace.rate_bps, false, 256, 2) == 512.0 * 1024.0,
          "two active WAN peers share the 4x ceiling");
    proto::SxAimd split;
    split.on_window(wan, 256, 0, 1.0, 2);
    check(split.rate_bps == 160.0 * 1024.0, "a WAN peer seeds at its share of the pace when two peers are active");
    // Sustained WAN UDP loss cuts a seeded AIMD rate even with no resend, RTT rise or quality signal.
    proto::SxAimd lossy;
    lossy.on_window(wan, 256, 0, 1.0);
    const double seeded = lossy.rate_bps;
    LinkMetrics wanLoss = wan;
    wanLoss.udp_loss_pct = 3.0;
    lossy.on_window(wanLoss, 256, 0, 2.0);
    check(lossy.rate_bps < seeded, "WAN UDP loss of 3% cuts a seeded AIMD rate");

    // One 10 s UDP loss reading produces at most one AIMD cut across ten 1 Hz ticks; a second reading cuts again.
    {
        proto::SxAimd once;
        once.on_window(wan, 256, 0, 1.0);
        LinkMetrics lm = wan;
        lm.set_udp_loss(2.5);
        int cuts = 0;
        for (int i = 0; i < 10; ++i)
        {
            const double prev = once.rate_bps;
            once.on_window(lm, 256, 0, 2.0 + i);
            if (once.rate_bps < prev)
                ++cuts;
        }
        check(cuts == 1, "one 2.5% UDP loss reading produces exactly one AIMD cut across 10 ticks");
        check(lm.is_degraded(), "UDP loss reading remains visible to is_degraded() after AIMD consumes it");
        const double before_second = once.rate_bps;
        lm.set_udp_loss(2.5);
        once.on_window(lm, 256, 0, 12.0);
        check(once.rate_bps < before_second, "a second 2.5% UDP loss reading produces a second AIMD cut");
    }

    // One 2.5 s SDR quality reading produces at most one AIMD cut across five 1 Hz ticks; a second reading cuts again.
    {
        proto::SxAimd once;
        once.on_window(wan, 256, 0, 1.0);
        LinkMetrics lm = wan;
        lm.set_quality(0.85f);
        int cuts = 0;
        for (int i = 0; i < 5; ++i)
        {
            const double prev = once.rate_bps;
            once.on_window(lm, 256, 0, 2.0 + i);
            if (once.rate_bps < prev)
                ++cuts;
        }
        check(cuts == 1, "one low quality_min reading produces exactly one AIMD cut across 5 ticks");
        check(lm.is_degraded(), "low quality_min remains visible to is_degraded() after AIMD consumes it");
        const double before_second = once.rate_bps;
        lm.set_quality(0.85f);
        once.on_window(lm, 256, 0, 7.0);
        check(once.rate_bps < before_second, "a second low quality_min reading produces a second AIMD cut");
    }

    // A LAN RTT that rises with disk or tick jitter and no loss does not cut the rate; a large rise does.
    LinkMetrics jitter = lan;
    jitter.rtt_ms = 60.0;
    proto::SxAimd lanAimd;
    lanAimd.on_window(jitter, 256, 0, 1.0);
    check(lanAimd.rate_bps == 1750.0 * 1024.0, "LAN RTT jitter below 2.5x the floor plus 50 ms does not cut");
    jitter.rtt_ms = 100.0;
    lanAimd.on_window(jitter, 256, 0, 2.0);
    check(lanAimd.rate_bps < 1750.0 * 1024.0 && lanAimd.rate_bps > 1200.0 * 1024.0,
          "LAN RTT past 2.5x the floor plus 50 ms cuts the rate to 70%");

    // Real loss halves the rate and the burst.
    LinkMetrics degraded = lan;
    degraded.rtt_min_ms = 80.0; // a routed path, so the halved rate is the WAN rate
    degraded.quality_min = 0.5f;
    check(degraded.is_degraded(), "quality below 0.9 is degraded");
    const SxPace d = proto::sx_pace(degraded, 256);
    check(d.rate_bps == 128.0 * 1024.0, "degraded LAN falls back to the halved WAN rate");
    check(d.burst_b < wanPace.burst_b, "degraded burst shrinks with the rate");
    check(d.rate_bps * 0.25 <= d.burst_b + 1.0, "burst still covers a quarter second of the rate");

    // Loopback is LAN even with no address hint.
    LinkMetrics loop;
    loop.is_loopback = true;
    loop.rtt_ms = 90.0;
    check(loop.is_lan(), "loopback is LAN");

    if (fails)
    {
        std::printf("test_sxpace: %d failure(s)\n", fails);
        return 1;
    }
    std::printf("test_sxpace: ok\n");
    return 0;
}
