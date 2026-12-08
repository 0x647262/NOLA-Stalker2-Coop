#pragma once
// Header pressure fallback: when a datagram still crosses the diagnostic
// threshold after #MH is gone, strip optional/diagnostic x1 tags in priority
// order. NPC, app and movement tags are never in this list.
#include <string>
#include <string_view>
#include <vector>

namespace s2r_budget
{
    inline const std::vector<std::string>& optional_tags()
    {
        static const std::vector<std::string> t{"MH"};
        return t;
    }

    inline bool has_tag(std::string_view txt, std::string_view tag)
    {
        const std::string pat = "#" + std::string(tag) + ":";
        return txt.find(pat) != std::string_view::npos;
    }

    inline std::vector<std::string> present(std::string_view txt)
    {
        std::vector<std::string> out;
        for (const std::string& t : optional_tags())
            if (has_tag(txt, t)) out.push_back(t);
        return out;
    }

    inline size_t next_tag(std::string_view txt, size_t pos)
    {
        for (size_t i = pos; i < txt.size(); ++i)
        {
            if (txt[i] != '#' || i + 2 >= txt.size()) continue;
            unsigned char c = (unsigned char)txt[i + 1];
            if (!(c >= 'A' && c <= 'Z')) continue;
            size_t j = i + 2;
            while (j < txt.size() && ((txt[j] >= 'A' && txt[j] <= 'Z') || (txt[j] >= '0' && txt[j] <= '9'))) ++j;
            if (j < txt.size() && txt[j] == ':') return i;
        }
        return std::string_view::npos;
    }

    inline std::string strip(std::string_view txt, std::string_view tag)
    {
        const std::string pat = "#" + std::string(tag) + ":";
        size_t pos = 0;
        std::string out;
        bool any = false;
        while (pos < txt.size())
        {
            const size_t p = txt.find(pat, pos);
            if (p == std::string_view::npos)
            {
                if (!any) return std::string(txt);
                out.append(txt.substr(pos));
                break;
            }
            if (!any)
            {
                out.reserve(txt.size());
                any = true;
            }
            out.append(txt.substr(pos, p - pos));
            size_t e = next_tag(txt, p + pat.size());
            if (e == std::string_view::npos) break;
            pos = e;
        }
        return any ? out : std::string(txt);
    }
}
