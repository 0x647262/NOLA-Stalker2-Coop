#pragma once
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "s2m_savefile.h"

namespace lsh
{
enum class Why : uint8_t
{
    hold = 0,
    off,
    host,
    norelay,
    joined,
    notload,
    nobegin,
    badbuf
};

inline const char *why_name(Why w)
{
    switch (w)
    {
    case Why::hold:
        return "hold";
    case Why::off:
        return "off";
    case Why::host:
        return "host";
    case Why::norelay:
        return "norelay";
    case Why::joined:
        return "joined";
    case Why::notload:
        return "notload";
    case Why::nobegin:
        return "nobegin";
    case Why::badbuf:
        return "badbuf";
    }
    return "?";
}

struct Gate
{
    int64_t flag = 1, sxjoin = 0, wpkg = 1;
    bool client = false, relay = false, joined = false;
    bool loadDelegate = false;
    bool loadBegan = false;
    uint8_t code = 0;
    uint64_t rawNum = 0;
    uint32_t rawHead = 0;
};

inline bool plausible_sav_version(uint32_t v)
{
    return s2m_savefile::known_version(v) || (v >= 0xBF && v <= 0x1FF);
}

inline Why decide(const Gate &g)
{
    if (g.flag != 1 || g.sxjoin != 1 || g.wpkg != 1)
        return Why::off;
    if (!g.client)
        return Why::host;
    if (!g.loadDelegate)
        return Why::notload;
    if (!g.loadBegan)
        return Why::nobegin;
    if (g.code != 0 || g.rawNum < 1024 || !plausible_sav_version(g.rawHead))
        return Why::badbuf;
    if (!g.relay)
        return Why::norelay;
    if (g.joined)
        return Why::joined;
    return Why::hold;
}

inline bool strip_wanted(const Gate &g, int64_t flag)
{
    return flag == 1 && g.loadDelegate && g.loadBegan && g.code == 0 && g.rawNum >= 1024 &&
           plausible_sav_version(g.rawHead);
}

// What one GameThread tick does with the hold. The engine deserialize runs exactly once per hold:
// re-arming spliceReady after a resume would re-parse the 20-25 MB save (another multi-second freeze)
// and re-apply the spliced items/quests.
enum class Kind : uint8_t
{
    idle = 0,    // not holding: track_joined + prefetch expiry only
    hold,        // holding, no worker: poll for the host world
    spliceWait,  // worker building the spliced save
    spliceReady, // worker produced a save: install it and run the one engine deserialize
    spliceFail   // worker refused: release the client's own save
};

struct TickIn
{
    bool holding = false;  // g_h.on
    bool splicing = false; // g_h.splicing
    int jobState = 0;      // Job::st: 0 still running, 1 spliced, anything else failed
};

inline Kind next_kind(const TickIn &in)
{
    if (!in.holding)
        return Kind::idle;
    if (!in.splicing)
        return Kind::hold;
    if (in.jobState == 0)
        return Kind::spliceWait;
    return in.jobState == 1 ? Kind::spliceReady : Kind::spliceFail;
}

// The UE5 save deserialize of the spliced save runs on the GameThread (~6 s for a 25 MB join save)
// and cannot be offloaded, so the mod must keep advertising "busy" for its whole duration: the hang
// watchdog skips its reports while loading, and the save/bodies hooks stay out of the load.
struct BusyIn
{
    bool holding = false;  // g_h.on: we intercepted the load and are waiting/splicing
    bool resuming = false; // g_resume: the engine is deserializing the save we handed back
};

inline bool busy(const BusyIn &b)
{
    return b.holding || b.resuming;
}

// The spliced save can be moved into the buffer the engine already allocated for the client's own
// save, which keeps the join frame free of a ~25 MB allocation and of the matching free.
inline bool fits_in_place(const void *dst, int32_t cap, size_t bytes)
{
    return dst != nullptr && cap > 0 && bytes > 0 && bytes <= (size_t)cap;
}

// A save transfer delivers hundreds of packets per second where ordinary traffic stays far below: true when the
// packets received between two samples (at least a quarter second apart) arrived at a bulk-transfer rate.
inline bool tx_burst(uint64_t rxPrev, double prevAt, uint64_t rx, double now, double minPktPerSec = 250.0)
{
    return prevAt > 0.0 && now - prevAt >= 0.25 && rx >= rxPrev &&
           static_cast<double>(rx - rxPrev) / (now - prevAt) >= minPktPerSec;
}

inline long long epoch_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

enum class Step : uint8_t
{
    wait = 0,
    timeout,
    silent
};

inline Step step(double t, double t0, double wait, double rxAt, double silentMax)
{
    if (t - t0 > wait)
        return Step::timeout;
    if (t - rxAt > silentMax)
        return Step::silent;
    return Step::wait;
}

inline double host_wait_base(double t, double t0, double curBase, bool hostLoadingOrHeld, double hostMax = 600.0)
{
    if (curBase < t0)
        curBase = t0;
    if (hostLoadingOrHeld && std::isfinite(t) && std::isfinite(t0) && (t - t0) <= hostMax)
        return t > curBase ? t : curBase;
    return curBase;
}

struct Ap
{
    std::optional<std::string> cid, w;
    int n = 0;
    bool stamped = false;
};

inline bool word(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!std::isalnum((unsigned char)c))
            return false;
    return true;
}

inline Ap parse_ap(const std::string &d)
{
    Ap a;
    std::vector<std::string> ls;
    size_t p = 0;
    while (p <= d.size())
    {
        size_t e = d.find('\n', p);
        if (e == std::string::npos)
        {
            ls.push_back(d.substr(p));
            break;
        }
        ls.push_back(d.substr(p, e - p));
        p = e + 1;
    }
    if (!d.empty() && d.back() == '\n' && !ls.empty() && ls.back().empty())
        ls.pop_back();
    const std::string fmt = "#S2CA 1";
    std::string head = ls.empty() ? std::string() : ls[0];
    std::string pre = fmt + " ";
    if (head.size() > pre.size() && head.compare(0, pre.size(), pre) == 0 && word(head.substr(pre.size())))
        a.cid = head.substr(pre.size());
    if (head != fmt && !a.cid)
        return a;
    a.stamped = true;
    for (size_t i = 1; i < ls.size(); ++i)
    {
        const std::string &ln = ls[i];
        size_t q = 0;
        while (q < ln.size() && ln[q] >= '0' && ln[q] <= '9')
            ++q;
        if (q > 0 && q + 1 < ln.size() && ln[q] == '\t')
            a.n += std::atoi(ln.substr(0, q).c_str());
        else if (!a.w && ln.size() > 2 && ln[0] == 'W' && ln[1] == '\t' && word(ln.substr(2)))
            a.w = ln.substr(2);
    }
    return a;
}

inline bool is_other(const Ap &a, const std::string &cid, int64_t cswc)
{
    return (a.cid && *a.cid != cid) || (!a.cid && a.n > 0) || (cswc == 1 && a.w != std::optional<std::string>(cid));
}

struct OverridePosInput
{
    bool ok = false;
    bool has_pos = false;
    double recv = -1.0;
    double now = 0.0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double maxAge = 15.0;
    double xyMax = 5000000.0;
    double zMin = -20000.0;
    double zMax = 1000000.0;
};

inline bool pos_in_world(double x, double y, double z, double xyMax = 5000000.0, double zMin = -20000.0,
                         double zMax = 1000000.0)
{
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return false;
    if (std::fabs(x) > xyMax || std::fabs(y) > xyMax)
        return false;
    if (z < zMin || z > zMax)
        return false;
    return true;
}

inline bool override_pos_ok(const OverridePosInput &in)
{
    if (!in.ok || !in.has_pos)
        return false;
    if (!std::isfinite(in.now) || !std::isfinite(in.recv) || in.recv < 0.0)
        return false;
    if (!std::isfinite(in.maxAge) || in.maxAge <= 0.0)
        return false;
    const double age = in.now - in.recv;
    if (!(age >= 0.0 && age < in.maxAge))
        return false;
    return pos_in_world(in.x, in.y, in.z, in.xyMax, in.zMin, in.zMax);
}

inline bool prefetch_valid(const std::string &id, double at, double now, double maxAge = 30.0)
{
    return !id.empty() && std::isfinite(at) && std::isfinite(now) && now >= at && (now - at) < maxAge;
}

inline bool prefetch_expired(const std::string &id, double at, double now, double maxAge = 30.0)
{
    return !id.empty() && !prefetch_valid(id, at, now, maxAge);
}

inline bool read_raw_player_pos(const std::string &raw, float out[3])
{
    if (!out || raw.size() < s2m_savefile::kMinRawBytes)
        return false;
    try
    {
        s2m_savefile::Parsed P = s2m_savefile::parse(raw, false);
        if (P.unit.atPos == 0 || P.unit.atPos + 12 > raw.size())
            return false;
        float pos[3] = {};
        std::memcpy(pos, raw.data() + P.unit.atPos, 12);
        if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]))
            return false;
        out[0] = pos[0];
        out[1] = pos[1];
        out[2] = pos[2];
        return true;
    }
    catch (...)
    {
        return false;
    }
}

// logfmt fields for the quickslot restore of one load: the act word, why, and the slots the record held.
inline std::string quick_note(const char *act, std::string why, const std::optional<std::array<std::string, 4>> &q)
{
    for (char &c : why)
        if (c == ' ' || c == '"' || c == '=')
            c = '_';
    std::string s = std::string("act=") + act;
    if (!why.empty() && why != act)
        s += " why=" + why;
    s += " slots=";
    for (size_t k = 0; k < 4; ++k)
        s += (k ? "," : "") + (q && !(*q)[k].empty() ? (*q)[k] : std::string("-"));
    return s;
}

// Why a load restored no quickslots from a record. A spliced save carries the donor's own. The legacy world package
// has no envelope field, so the only record it can meet is the client's own capture of its saves this session.
inline const char *quick_missing_why(bool fresh, bool legacyPackage)
{
    if (!fresh)
        return "splice_donor";
    return legacyPackage ? "legacy_package" : "no_record";
}

struct SpawnPosInput
{
    bool hasHostLive = false;
    double hostLive[3] = {0.0, 0.0, 0.0};
    bool hasHostPkg = false;
    double hostPkg[3] = {0.0, 0.0, 0.0};
    bool sameCampaign = false;
    bool allowClientPos = true;
    bool hasClientPos = false;
    double clientPos[3] = {0.0, 0.0, 0.0};
    double leashM = 350.0;
    double maxDzCm = 2500.0;
    double xyMax = 5000000.0;
    double zMin = -20000.0;
    double zMax = 1000000.0;
};

struct SpawnPosOut
{
    bool hasPos = false;
    float pos[3] = {0.0f, 0.0f, 0.0f};
    double distM = -1.0;
    const char *src = "none";
};

inline SpawnPosOut decide_spawn_pos(const SpawnPosInput &in)
{
    SpawnPosOut out;
    bool hasHost = false;
    double hx = 0.0, hy = 0.0, hz = 0.0;
    const char *hostSrc = "none";
    if (in.hasHostLive && pos_in_world(in.hostLive[0], in.hostLive[1], in.hostLive[2], in.xyMax, in.zMin, in.zMax))
    {
        hasHost = true;
        hx = in.hostLive[0];
        hy = in.hostLive[1];
        hz = in.hostLive[2];
        hostSrc = "host_live";
    }
    else if (in.hasHostPkg && pos_in_world(in.hostPkg[0], in.hostPkg[1], in.hostPkg[2], in.xyMax, in.zMin, in.zMax))
    {
        hasHost = true;
        hx = in.hostPkg[0];
        hy = in.hostPkg[1];
        hz = in.hostPkg[2];
        hostSrc = "host_pkg";
    }
    if (!hasHost)
        return out;

    const bool cliOk = in.allowClientPos && in.sameCampaign && in.hasClientPos &&
                       pos_in_world(in.clientPos[0], in.clientPos[1], in.clientPos[2], in.xyMax, in.zMin, in.zMax);
    if (cliOk)
    {
        const double dx = in.clientPos[0] - hx;
        const double dy = in.clientPos[1] - hy;
        const double dz = std::fabs(in.clientPos[2] - hz);
        const double distCm = std::hypot(dx, dy);
        out.distM = distCm / 100.0;
        const double leashCm = (std::isfinite(in.leashM) && in.leashM > 0.0) ? (in.leashM * 100.0) : 0.0;
        const bool dzOk = std::isfinite(in.maxDzCm) && in.maxDzCm >= 0.0 && dz <= in.maxDzCm;
        if (distCm <= leashCm && dzOk)
        {
            out.hasPos = true;
            out.pos[0] = static_cast<float>(in.clientPos[0]);
            out.pos[1] = static_cast<float>(in.clientPos[1]);
            out.pos[2] = static_cast<float>(in.clientPos[2]);
            out.src = "client_leash";
            return out;
        }
    }

    out.hasPos = true;
    out.pos[0] = static_cast<float>(hx);
    out.pos[1] = static_cast<float>(hy);
    out.pos[2] = static_cast<float>(hz);
    out.src = hostSrc;
    return out;
}
} // namespace lsh
