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

    // The RTT floor separates queueing from path latency on links with no hint.
    LinkMetrics floored;
    floored.rtt_ms = 95.0;
    floored.rtt_min_ms = 30.0;
    check(floored.is_lan(), "a low RTT floor marks a batched LAN without an address hint");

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
