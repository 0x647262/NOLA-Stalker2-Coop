#pragma once
#include <cctype>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace s2m_equip
{
    struct Row
    {
        std::string sid;
        std::string kind;
        std::optional<std::string> ammo;
        std::optional<int> max;
    };

    template <typename Fn>
    inline void parse(std::string_view text, Fn&& on_row)
    {
        auto has_ws = [](std::string_view s) {
            for (unsigned char c : s)
                if (std::isspace(c)) return true;
            return false;
        };
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t nl = text.find('\n', pos);
            std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
            pos = nl == std::string_view::npos ? text.size() : nl + 1;
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.empty()) continue;

            size_t t1 = line.find('\t');
            if (t1 == std::string_view::npos) continue;
            size_t t2 = line.find('\t', t1 + 1);
            if (t2 == std::string_view::npos) continue;
            size_t t3 = line.find('\t', t2 + 1);
            if (t3 == std::string_view::npos) continue;
            size_t t4 = line.find('\t', t3 + 1);

            std::string_view f0 = line.substr(0, t1);
            std::string_view f1 = line.substr(t1 + 1, t2 - t1 - 1);
            std::string_view f2 = line.substr(t2 + 1, t3 - t2 - 1);
            std::string_view f3 = line.substr(t3 + 1, t4 == std::string_view::npos ? std::string_view::npos : t4 - t3 - 1);

            if (f0.empty() || has_ws(f0) || has_ws(f1) || has_ws(f2)) continue;

            Row r;
            r.sid.assign(f0);
            r.kind.assign(f1);
            if (!f2.empty()) r.ammo.emplace(f2);

            size_t b = 0;
            while (b < f3.size() && std::isspace((unsigned char)f3[b])) ++b;
            size_t e = b;
            while (e < f3.size() && !std::isspace((unsigned char)f3[e])) ++e;
            if (e > b)
            {
                std::string tok(f3.substr(b, e - b));
                char* end = nullptr;
                long v = std::strtol(tok.c_str(), &end, 10);
                if (end && *end == '\0') r.max = static_cast<int>(v);
            }

            on_row(std::move(r));
        }
    }
}
