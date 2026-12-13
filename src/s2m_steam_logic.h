#pragma once
#include <cstdint>
#include <string>
#include <utility>

#include "s2m_text.h"
#include "s2r_steam.h"

namespace nola_steam
{
inline std::string fill(const std::string &t, const s2r::SteamNote &n, const std::string &why = {})
{
    const std::pair<const char *, std::string> keys[] = {{"{name}", n.name.empty() ? std::string("?") : n.name},
                                                         {"{n}", std::to_string(n.n)},
                                                         {"{max}", std::to_string(n.max)},
                                                         {"{id}", std::to_string(n.lobby)},
                                                         {"{code}", n.join_code},
                                                         {"{why}", why}};
    std::string o;
    size_t i = 0;
    while (i < t.size())
    {
        bool hit = false;
        for (auto &[k, v] : keys)
        {
            size_t kl = std::char_traits<char>::length(k);
            if (t.compare(i, kl, k) == 0)
            {
                o += v;
                i += kl;
                hit = true;
                break;
            }
        }
        if (!hit)
            o += t[i++];
    }
    return o;
}

constexpr int ENTER_BANNED = 6;
constexpr int ENTER_CLAN_DISABLED = 8;
constexpr int ENTER_COMMUNITY_BAN = 9;
constexpr int ENTER_MEMBER_BLOCKED_YOU = 10;
constexpr int ENTER_YOU_BLOCKED_MEMBER = 11;

inline std::string why(nola_text::Lang l, const s2r::SteamNote &n)
{
    using nola_text::T;
    if (n.transport == s2r::SteamNote::Transport::eos)
    {
        switch (n.code)
        {
        case s2r::steam::ENTER_DOESNT_EXIST:
            return nola_text::tx(T::eos_why_gone, l);
        case s2r::steam::ENTER_FULL:
            return nola_text::tx(T::eos_why_full, l);
        case s2r::steam::ENTER_NOT_NOLA:
            return nola_text::tx(T::steam_why_not_nola, l);
        case s2r::steam::ENTER_NO_HOST:
            return nola_text::tx(T::steam_why_no_host, l);
        case s2r::steam::ENTER_WIRE_MISMATCH:
            return nola_text::tx(T::steam_why_wire, l);
        default:
            return nola_text::tx(T::eos_why_error, l);
        }
    }
    switch (n.code)
    {
    case s2r::steam::ENTER_DOESNT_EXIST:
        return nola_text::tx(T::steam_why_gone, l);
    case s2r::steam::ENTER_NOT_ALLOWED:
        return nola_text::tx(T::steam_why_denied, l);
    case s2r::steam::ENTER_FULL:
        return nola_text::tx(T::steam_why_full, l);
    case s2r::steam::ENTER_ERROR:
        return nola_text::tx(T::steam_why_error, l);
    case ENTER_BANNED:
        return nola_text::tx(T::steam_why_banned, l);
    case s2r::steam::ENTER_LIMITED:
        return nola_text::tx(T::steam_why_limited, l);
    case ENTER_CLAN_DISABLED:
        return nola_text::tx(T::steam_why_clan, l);
    case ENTER_COMMUNITY_BAN:
        return nola_text::tx(T::steam_why_community, l);
    case ENTER_MEMBER_BLOCKED_YOU:
        return nola_text::tx(T::steam_why_blocked_you, l);
    case ENTER_YOU_BLOCKED_MEMBER:
        return nola_text::tx(T::steam_why_you_blocked, l);
    case s2r::steam::ENTER_NOT_NOLA:
        return nola_text::tx(T::steam_why_not_nola, l);
    case s2r::steam::ENTER_NO_HOST:
        return nola_text::tx(T::steam_why_no_host, l);
    case s2r::steam::ENTER_WIRE_MISMATCH:
        return nola_text::tx(T::steam_why_wire, l);
    }
    return nola_text::tx(n.why.empty() ? T::steam_why_error : T::steam_why_unknown, l);
}

inline std::string text(const s2r::SteamNote &n, nola_text::Lang l, bool dev)
{
    using K = s2r::SteamNote::Kind;
    using nola_text::T;
    auto t = [&](T id) { return nola_text::tx(id, l); };
    const bool eos = n.transport == s2r::SteamNote::Transport::eos;
    switch (n.kind)
    {
    case K::hosting:
        return fill(t(eos ? T::eos_hosting : dev ? T::steam_hosting_id : T::steam_hosting), n);
    case K::closed:
        return t(eos ? T::eos_closed : T::steam_closed);
    case K::member_in:
        return fill(t(T::steam_member_in), n);
    case K::member_out:
        return fill(t(T::steam_member_out), n);
    case K::host_left:
        return fill(t(eos ? T::eos_host_left : T::steam_host_left), n);
    case K::join_fail:
        return fill(t(eos ? T::eos_fail : T::steam_fail), n, why(l, n));
    case K::unavailable:
        return t(eos ? T::eos_unavailable : T::steam_unavailable);
    case K::wire_mismatch:
        return t(T::wire_mismatch);
    case K::joined:
    case K::none:
        return {};
    }
    return {};
}
} // namespace nola_steam
