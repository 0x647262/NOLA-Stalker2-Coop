#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace nola
{
enum class LogLevel : uint8_t
{
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
    Off = 4
};

inline const char *log_level_name(LogLevel lvl)
{
    switch (lvl)
    {
    case LogLevel::Debug:
        return "debug";
    case LogLevel::Info:
        return "info";
    case LogLevel::Warn:
        return "warn";
    case LogLevel::Error:
        return "error";
    case LogLevel::Off:
        return "silent";
    }
    return "info";
}

inline bool parse_log_level(std::string_view s, LogLevel &out)
{
    auto ieq = [](std::string_view a, const char *b) {
        size_t i = 0;
        for (; b[i] && i < a.size(); ++i)
        {
            unsigned char ca = (unsigned char)a[i];
            if (ca >= 'A' && ca <= 'Z')
                ca = (unsigned char)(ca + 32);
            if (ca != (unsigned char)b[i])
                return false;
        }
        return b[i] == 0 && i == a.size();
    };
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    if (ieq(s, "debug") || ieq(s, "dbg") || ieq(s, "verbose"))
    {
        out = LogLevel::Debug;
        return true;
    }
    if (ieq(s, "info") || ieq(s, "inf") || ieq(s, "normal"))
    {
        out = LogLevel::Info;
        return true;
    }
    if (ieq(s, "warn") || ieq(s, "warning"))
    {
        out = LogLevel::Warn;
        return true;
    }
    if (ieq(s, "error") || ieq(s, "err"))
    {
        out = LogLevel::Error;
        return true;
    }
    if (ieq(s, "silent") || ieq(s, "off") || ieq(s, "none"))
    {
        out = LogLevel::Off;
        return true;
    }
    return false;
}

// Quotes a logfmt value when it is empty or holds a space or control byte, a byte >= 0x7F, '"', '\\' or '='. Inside the
// quotes '"' and '\\' are backslash-escaped, newline, carriage return and tab become \n, \r and \t, and every other
// byte below 0x20 and 0x7F becomes \xHH, so a value can never break the line or cut it short at a NUL.
inline std::string lf_q(std::string_view s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return std::string(s);
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back(static_cast<char>(c));
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else if (c < 0x20 || c == 0x7F)
        {
            static constexpr char kHex[] = "0123456789abcdef";
            o += "\\x";
            o.push_back(kHex[c >> 4]);
            o.push_back(kHex[c & 0xF]);
        }
        else
            o.push_back(static_cast<char>(c));
    }
    o.push_back('"');
    return o;
}
} // namespace nola
