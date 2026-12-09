#pragma once
// Non-throwing, locale-independent numeric parsers built on <charconv>.
// Strict whole-slice matching: rejects empty strings, leading whitespace,
// leading '+', trailing garbage, and out-of-range values without mutating `out`.
#include <charconv>
#include <cstdint>
#include <string_view>

namespace nola
{
    [[nodiscard]] inline bool parse_i64(std::string_view sv, int64_t& out) noexcept
    {
        if (sv.empty()) return false;
        int64_t v = 0;
        const char* const end = sv.data() + sv.size();
        const auto [ptr, ec] = std::from_chars(sv.data(), end, v);
        if (ec != std::errc{} || ptr != end) return false;
        out = v;
        return true;
    }

    [[nodiscard]] inline bool parse_i32(std::string_view sv, int32_t& out) noexcept
    {
        if (sv.empty()) return false;
        int32_t v = 0;
        const char* const end = sv.data() + sv.size();
        const auto [ptr, ec] = std::from_chars(sv.data(), end, v);
        if (ec != std::errc{} || ptr != end) return false;
        out = v;
        return true;
    }

    [[nodiscard]] inline bool parse_f64(std::string_view sv, double& out) noexcept
    {
        if (sv.empty()) return false;
        double v = 0.0;
        const char* const end = sv.data() + sv.size();
        const auto [ptr, ec] = std::from_chars(sv.data(), end, v);
        if (ec != std::errc{} || ptr != end) return false;
        out = v;
        return true;
    }
}
