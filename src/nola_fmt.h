#pragma once
#include <cstdarg>
#include <cstdio>
#include <string>

namespace nola
{
namespace fmt_detail
{
// A va_list copy that is released on every exit, including an exception.
struct VaCopy
{
    va_list ap;
    explicit VaCopy(va_list src)
    {
        va_copy(ap, src);
    }
    ~VaCopy()
    {
        va_end(ap);
    }
    VaCopy(const VaCopy &) = delete;
    VaCopy &operator=(const VaCopy &) = delete;
};

// `out` holds the `n` characters the first pass measured and `n2` is what the second pass returned. A failed second
// pass leaves nothing worth keeping; a shorter one cuts the string to what it wrote. A longer one cannot overrun
// the buffer, which is `n` characters.
inline void settle_second_pass(std::string &out, size_t n, int n2)
{
    if (n2 < 0)
        out.clear();
    else if (static_cast<size_t>(n2) < n)
        out.resize(static_cast<size_t>(n2));
}
} // namespace fmt_detail

// printf into a std::string with no length limit. A format error yields an empty string. The first pass writes into a
// stack buffer, so output that fits it costs one vsnprintf and one allocation; longer output is formatted a second time
// into the string itself.
inline std::string vfmt(const char *f, va_list ap)
{
    fmt_detail::VaCopy ap2(ap);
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
            fmt_detail::settle_second_pass(out, static_cast<size_t>(n),
                                           std::vsnprintf(out.data(), out.size() + 1, f, ap2.ap));
        }
    }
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
