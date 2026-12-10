#pragma once
#include "s2x_hot_reg.h"
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#if __has_include(<polyhook2/Detour/x64Detour.hpp>)
#include <polyhook2/Detour/x64Detour.hpp>

namespace x0::hot
{
class Detour : public PLH::x64Detour, public DetourHandle
{
  public:
    Detour(uint64_t fn, uint64_t cb, uint64_t *tramp) : PLH::x64Detour(fn, cb, tramp)
    {
        std::lock_guard<std::mutex> g(reg().mu);
        reg().dets.push_back(this);
    }
    ~Detour() override
    {
        std::lock_guard<std::mutex> g(reg().mu);
        auto &v = reg().dets;
        v.erase(std::remove(v.begin(), v.end(), static_cast<DetourHandle *>(this)), v.end());
    }
    bool is_hooked() override
    {
        return isHooked();
    }
    bool unhook_safe() override
    {
        return unHookHot();
    }
    bool unHookHot()
    {
        if (!m_hooked)
            return false;
        // Restore original .text prologue while keeping ~110 B trampoline, valloc2 region,
        // and user g_*Tramp valid for any in-flight off-thread detour callers.
        m_trampoline = 0;
        m_userTrampVar = nullptr;
        m_valloc2_region = {};
        return PLH::x64Detour::unHook();
    }
};
} // namespace x0::hot
#endif

namespace x0::hot
{
struct HotSessionHandoff
{
    bool active = false;
    std::string role;
    bool world_loaded = false;
    bool force_rejoin = false;
    uint32_t hot_epoch = 0;
    uint64_t steam_lobby = 0;
    uint64_t steam_peer_ids[4] = {};
    int steam_peer_count = 0;
    std::string ip_peer;
    int ip_port = 0;
    int csave_store = 0;
    uint64_t flow_obj = 0;
    bool bridge_on = false;
    long long target_gen = 0;
    std::string shadow_path;
    uint32_t shadow_epoch = 0;
};

namespace handoff
{
inline std::string clean_field(std::string_view s)
{
    std::string o;
    o.reserve(s.size());
    for (char c : s)
        if (c != '\n' && c != '\r' && c != '\t' && c != '=')
            o.push_back(c);
    return o;
}

inline std::string serialize(const HotSessionHandoff &h)
{
    std::string o = "v1\n";
    o += "active=" + std::to_string(h.active ? 1 : 0) + "\n";
    o += "role=" + clean_field(h.role) + "\n";
    o += "world_loaded=" + std::to_string(h.world_loaded ? 1 : 0) + "\n";
    o += "force_rejoin=" + std::to_string(h.force_rejoin ? 1 : 0) + "\n";
    o += "hot_epoch=" + std::to_string(h.hot_epoch) + "\n";
    o += "steam_lobby=" + std::to_string(static_cast<unsigned long long>(h.steam_lobby)) + "\n";
    const int npeers = h.steam_peer_count < 0 ? 0 : (h.steam_peer_count > 4 ? 4 : h.steam_peer_count);
    o += "steam_peer_count=" + std::to_string(npeers) + "\n";
    for (int i = 0; i < 4; ++i)
        o += "steam_peer_" + std::to_string(i) + "=" +
             std::to_string(static_cast<unsigned long long>(h.steam_peer_ids[i])) + "\n";
    o += "ip_peer=" + clean_field(h.ip_peer) + "\n";
    o += "ip_port=" + std::to_string(h.ip_port) + "\n";
    o += "csave_store=" + std::to_string(h.csave_store) + "\n";
    o += "flow_obj=" + std::to_string(static_cast<unsigned long long>(h.flow_obj)) + "\n";
    o += "bridge_on=" + std::to_string(h.bridge_on ? 1 : 0) + "\n";
    o += "target_gen=" + std::to_string(h.target_gen) + "\n";
    o += "shadow_path=" + clean_field(h.shadow_path) + "\n";
    o += "shadow_epoch=" + std::to_string(h.shadow_epoch) + "\n";
    return o;
}

inline bool deserialize(std::string_view s, HotSessionHandoff &out)
{
    out = HotSessionHandoff{};
    if (s.rfind("v1\n", 0) != 0)
        return false;
    size_t i = 3;
    auto parse_u64 = [](std::string_view v, uint64_t &dst) {
        if (v.empty())
            return false;
        uint64_t x = 0;
        for (char c : v)
        {
            if (c < '0' || c > '9')
                return false;
            x = x * 10 + static_cast<uint64_t>(c - '0');
        }
        dst = x;
        return true;
    };
    while (i < s.size())
    {
        size_t e = s.find('\n', i);
        if (e == std::string_view::npos)
            e = s.size();
        std::string_view line = s.substr(i, e - i);
        i = e + 1;
        size_t eq = line.find('=');
        if (eq == std::string_view::npos)
            continue;
        std::string_view k = line.substr(0, eq);
        std::string_view v = line.substr(eq + 1);
        uint64_t u = 0;
        if (k == "active" && parse_u64(v, u))
            out.active = u != 0;
        else if (k == "role")
            out.role = std::string(v);
        else if (k == "world_loaded" && parse_u64(v, u))
            out.world_loaded = u != 0;
        else if (k == "force_rejoin" && parse_u64(v, u))
            out.force_rejoin = u != 0;
        else if (k == "hot_epoch" && parse_u64(v, u))
            out.hot_epoch = static_cast<uint32_t>(u);
        else if (k == "steam_lobby" && parse_u64(v, u))
            out.steam_lobby = u;
        else if (k == "steam_peer_count" && parse_u64(v, u))
            out.steam_peer_count = static_cast<int>(u > 4 ? 4 : u);
        else if (k == "steam_peer_0" && parse_u64(v, u))
            out.steam_peer_ids[0] = u;
        else if (k == "steam_peer_1" && parse_u64(v, u))
            out.steam_peer_ids[1] = u;
        else if (k == "steam_peer_2" && parse_u64(v, u))
            out.steam_peer_ids[2] = u;
        else if (k == "steam_peer_3" && parse_u64(v, u))
            out.steam_peer_ids[3] = u;
        else if (k == "ip_peer")
            out.ip_peer = std::string(v);
        else if (k == "ip_port" && parse_u64(v, u))
            out.ip_port = static_cast<int>(u);
        else if (k == "csave_store" && parse_u64(v, u))
            out.csave_store = static_cast<int>(u);
        else if (k == "flow_obj" && parse_u64(v, u))
            out.flow_obj = u;
        else if (k == "bridge_on" && parse_u64(v, u))
            out.bridge_on = u != 0;
        else if (k == "target_gen" && parse_u64(v, u))
            out.target_gen = static_cast<long long>(u);
        else if (k == "shadow_path")
            out.shadow_path = std::string(v);
        else if (k == "shadow_epoch" && parse_u64(v, u))
            out.shadow_epoch = static_cast<uint32_t>(u);
    }
    return true;
}

void register_capturer(std::function<void(HotSessionHandoff &)> fn);
const HotSessionHandoff &take();
bool save_shadow_blob(HotSessionHandoff &h, const void *data, size_t len);
bool take_shadow_blob(const HotSessionHandoff &h, std::vector<uint8_t> &out);
} // namespace handoff
} // namespace x0::hot
