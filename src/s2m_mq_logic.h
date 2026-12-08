#pragma once
#include <cstddef>
#include <string_view>

namespace s2m::mq
{
    inline bool is_main_sid(std::string_view sid)
    {
        auto starts = [](std::string_view s, std::string_view p) {
            return s.size() >= p.size() && s.substr(0, p.size()) == p;
        };
        auto digit = [](char c) { return c >= '0' && c <= '9'; };
        auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };

        if (starts(sid, "Arch_Bossfight")) return true;
        if (starts(sid, "Arch_E"))
        {
            size_t i = 6, d0 = i;
            while (i < sid.size() && digit(sid[i])) ++i;
            if (i > d0 && i < sid.size() && sid[i] == '_') return true;
        }
        if (sid.size() > 1 && sid[0] == 'E')
        {
            size_t i = 1, d0 = i;
            while (i < sid.size() && digit(sid[i])) ++i;
            if (i > d0 && starts(sid.substr(i), "_Duga")) return true;
        }
        size_t pos = starts(sid, "C_") ? 2 : 0;
        if (pos >= sid.size() || sid[pos] != 'E') return false;
        size_t i = pos + 1, d0 = i;
        while (i < sid.size() && digit(sid[i])) ++i;
        if (i == d0 || i >= sid.size() || sid[i] != '_') return false;
        ++i;
        size_t l0 = i;
        while (i < sid.size() && alpha(sid[i])) ++i;
        if (i == l0) return false;
        std::string_view k = sid.substr(l0, i - l0);
        return k == "MQ" || starts(k, "Boss") || starts(k, "Flashback");
    }
}
