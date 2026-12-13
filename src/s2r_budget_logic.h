#pragma once
// Header pressure fallback: when a datagram still crosses the diagnostic
// threshold after #MH is gone, strip optional/diagnostic x1 tags in priority
// order. NPC, app and movement tags are never in this list.
#include "nola_x1.h"

#include <string>
#include <string_view>
#include <vector>

namespace s2r_budget
{
inline const std::vector<std::string> &optional_tags()
{
    static const std::vector<std::string> t{"MH"};
    return t;
}

// Payloads run to the next header, so a '#' that starts no header stays in the payload.
constexpr nola::x1::End kEnd = nola::x1::End::next_header;

inline bool has_tag(std::string_view txt, std::string_view tag)
{
    nola::x1::Frame f;
    return nola::x1::find_frame(txt, tag, kEnd, f);
}

inline std::vector<std::string> present(std::string_view txt)
{
    std::vector<std::string> out;
    for (const std::string &t : optional_tags())
        if (has_tag(txt, t))
            out.push_back(t);
    return out;
}

inline std::string strip(std::string_view txt, std::string_view tag)
{
    size_t pos = 0;
    std::string out;
    nola::x1::Frame f;
    bool any = false;
    while (nola::x1::find_frame(txt, tag, kEnd, f, pos))
    {
        if (!any)
        {
            out.reserve(txt.size());
            any = true;
        }
        out.append(txt.substr(pos, f.begin - pos));
        pos = f.end;
    }
    if (!any)
        return std::string(txt);
    out.append(txt.substr(pos));
    return out;
}
} // namespace s2r_budget
