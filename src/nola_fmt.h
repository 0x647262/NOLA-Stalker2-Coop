#pragma once
#include <cstdarg>
#include <cstdio>
#include <string>

namespace nola
{
// printf into a std::string with no length limit. A format error yields an empty string. The first pass writes into a
// stack buffer, so output that fits it costs one vsnprintf and one allocation; longer output is formatted a second time
// into the string itself.
inline std::string vfmt(const char *f, va_list ap)
{
    va_list ap2;
    va_copy(ap2, ap);
    char b[1024];
    const int n = std::vsnprintf(b, sizeof b, f, ap);
    std::string out;
    if (n >= 0)
    {
        if (static_cast<size_t>(n) < sizeof b)
            out.assign(b, static_cast<size_t>(n));
        else
        {
            out.resize(static_cast<size_t>(n));
            std::vsnprintf(out.data(), out.size() + 1, f, ap2);
        }
    }
    va_end(ap2);
    return out;
}

inline std::string fmt(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    std::string out = vfmt(f, ap);
    va_end(ap);
    return out;
}
} // namespace nola
