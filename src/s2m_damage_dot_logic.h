#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace s2m_dot
{
inline constexpr double kDotPollPeriodS = 0.2;

struct Rule
{
    std::string id;
    std::string getFn;
    std::string setFn;
    std::string param;
    double from = 0.0;
    double to = 0.0;
};

inline bool ident_ok(std::string_view s) noexcept
{
    if (s.empty() || s.size() > 64)
        return false;
    for (char c : s)
    {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok)
            return false;
    }
    return true;
}

inline bool parse_double_exact(std::string_view tok, double &out) noexcept
{
    if (tok.empty())
        return false;
    double v = 0.0;
    const char *first = tok.data();
    const char *last = first + tok.size();
    const auto res = std::from_chars(first, last, v);
    if (res.ec != std::errc{} || res.ptr != last || !std::isfinite(v))
        return false;
    out = v;
    return true;
}

inline bool rule_valid(const Rule &r) noexcept
{
    return ident_ok(r.id) && ident_ok(r.getFn) && ident_ok(r.setFn) && ident_ok(r.param) && std::isfinite(r.from) &&
           std::isfinite(r.to) && r.to >= 0.0 && r.to < r.from;
}

template <class RowT> std::vector<Rule> parse_tsv(const std::vector<RowT> &rows)
{
    struct Draft
    {
        Rule r;
        bool hasFrom = false;
        bool hasTo = false;
        bool bad = false;
    };
    std::vector<Draft> drafts;
    for (const auto &row : rows)
    {
        if (row.key.size() != 2)
            continue;
        const std::string_view id = row.key[0];
        const std::string_view field = row.key[1];
        Draft *d = nullptr;
        for (auto &cur : drafts)
        {
            if (cur.r.id == id)
            {
                d = &cur;
                break;
            }
        }
        if (!d)
        {
            drafts.push_back(Draft{});
            d = &drafts.back();
            d->r.id = std::string(id);
        }
        if (field == "get")
            d->r.getFn = row.v;
        else if (field == "set")
            d->r.setFn = row.v;
        else if (field == "param")
            d->r.param = row.v;
        else if (field == "from")
        {
            if (parse_double_exact(row.v, d->r.from))
                d->hasFrom = true;
            else
                d->bad = true;
        }
        else if (field == "to")
        {
            if (parse_double_exact(row.v, d->r.to))
                d->hasTo = true;
            else
                d->bad = true;
        }
    }
    std::vector<Rule> out;
    out.reserve(drafts.size());
    for (auto &d : drafts)
    {
        if (d.hasFrom && d.hasTo && !d.bad && rule_valid(d.r))
            out.push_back(std::move(d.r));
    }
    return out;
}

inline bool should_clamp(const Rule &r, double cur) noexcept
{
    return std::isfinite(cur) && cur >= r.from;
}

struct DotThrottle
{
    bool wasActive = false;
    double lastAt = -1e9;

    bool due(double now, bool active, double periodS = kDotPollPeriodS) noexcept
    {
        if (!active)
        {
            wasActive = false;
            return false;
        }
        if (!wasActive)
        {
            wasActive = true;
            lastAt = now;
            return true;
        }
        if (now < lastAt || (now - lastAt) + 1e-6 >= periodS)
        {
            lastAt = now;
            return true;
        }
        return false;
    }

    void reset() noexcept
    {
        wasActive = false;
        lastAt = -1e9;
    }
};
} // namespace s2m_dot
