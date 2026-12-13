// Pure logic for relayed dialogue subtitles: the additive wire field on a mirrored voice entry, its
// bounds, the receiver's re-validation, and the small timing rules around it. No engine types, so
// the offline wshot test builds it directly.
//
// Wire form: `t<name>|<text>` as one extra comma-separated field after the existing fields of a
// `v` entry. Both parts are percent-encoded so neither `,` `;` `#` nor `|` can appear inside the
// field; an older peer stops at the unknown field and drops the rest of the entry.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace wsub
{
// Bounds of one subtitle, counted in code points (a character may be several bytes).
constexpr size_t kMaxChars = 300;
constexpr size_t kMaxNameChars = 48;
// Hard cap of the encoded field body in bytes. Non-Latin text costs six bytes per character once
// encoded, so this keeps one line from crowding the shared wire lane.
constexpr size_t kMaxWire = 960;
// The host keeps looking for a line's text for this long after the line started. It stays well inside
// the repeat gap of a receiver that predates subtitles, which would otherwise replay the resent entry.
constexpr double kLateWindow = 0.6;
// A text identical to the previous line's is only believed once the new line has run this long.
constexpr double kStaleAge = 0.35;

struct Sub
{
    std::string name, text;
    bool operator==(const Sub &o) const = default;
};

namespace detail
{
inline bool lead(unsigned char c)
{
    return (c & 0xC0) != 0x80;
}
inline size_t seq_len(unsigned char c)
{
    if (c >= 0xF0)
        return 4;
    if (c >= 0xE0)
        return 3;
    if (c >= 0xC0)
        return 2;
    return 1;
}
inline bool safe(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' ||
           c == '-' || c == ':' || c == '!' || c == '?' || c == '(' || c == ')';
}
inline int hexv(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}
inline bool ws(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}
} // namespace detail

// Number of code points in a UTF-8 string.
inline size_t cp_count(std::string_view s)
{
    size_t n = 0;
    for (unsigned char c : s)
        if (detail::lead(c))
            ++n;
    return n;
}

// Longest prefix of `s` with at most `maxCp` code points; never cuts a multi-byte character.
inline std::string_view cp_prefix(std::string_view s, size_t maxCp)
{
    size_t n = 0;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (!detail::lead(static_cast<unsigned char>(s[i])))
            continue;
        if (n == maxCp)
            return s.substr(0, i);
        ++n;
    }
    return s;
}

// Control characters become spaces, runs of white space collapse and the ends are trimmed, so a
// multi-line subtitle reads as one line and the wire never carries a raw newline.
inline std::string tidy(std::string_view s)
{
    std::string o;
    o.reserve(s.size());
    bool gap = false;
    for (unsigned char c : s)
    {
        if (c < 0x20 || c == 0x7F || detail::ws(c))
        {
            gap = !o.empty();
            continue;
        }
        if (gap)
            o.push_back(' ');
        gap = false;
        o.push_back(static_cast<char>(c));
    }
    return o;
}

// Removes rich-text markup (`<tag>` and `</>` runs) that a subtitle widget may carry; a `<` that does
// not open a closed tag is kept as text.
inline std::string strip_tags(std::string_view s)
{
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '<' && i + 1 < s.size() &&
            ((s[i + 1] >= 'A' && s[i + 1] <= 'Z') || (s[i + 1] >= 'a' && s[i + 1] <= 'z') || s[i + 1] == '/'))
        {
            const size_t close = s.find('>', i + 1);
            if (close != std::string_view::npos)
            {
                i = close;
                continue;
            }
        }
        o.push_back(s[i]);
    }
    return o;
}

// Percent-encodes `s`, stopping before the code point that would take the output past `budget`
// bytes. A space is `+`.
inline std::string enc(std::string_view s, size_t budget)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    size_t i = 0;
    while (i < s.size())
    {
        size_t len = std::min(detail::seq_len(static_cast<unsigned char>(s[i])), s.size() - i);
        std::string part;
        for (size_t k = 0; k < len; ++k)
        {
            const unsigned char c = static_cast<unsigned char>(s[i + k]);
            if (len == 1 && c == ' ')
                part.push_back('+');
            else if (len == 1 && detail::safe(c))
                part.push_back(static_cast<char>(c));
            else
            {
                part.push_back('%');
                part.push_back(kHex[c >> 4]);
                part.push_back(kHex[c & 0xF]);
            }
        }
        if (out.size() + part.size() > budget)
            break;
        out += part;
        i += len;
    }
    return out;
}

inline std::string dec(std::string_view s)
{
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        const char c = s[i];
        if (c == '+')
            o.push_back(' ');
        else if (c == '%' && i + 2 < s.size() && detail::hexv(s[i + 1]) >= 0 && detail::hexv(s[i + 2]) >= 0)
        {
            o.push_back(static_cast<char>((detail::hexv(s[i + 1]) << 4) | detail::hexv(s[i + 2])));
            i += 2;
        }
        else
            o.push_back(c);
    }
    return o;
}

// Wire field body for a subtitle, or empty when there is no text. The name and the text are tidied
// and cut at code-point bounds; the encoded whole never exceeds kMaxWire bytes.
inline std::string pack(std::string_view name, std::string_view text)
{
    const std::string t = tidy(strip_tags(text));
    if (t.empty())
        return {};
    const std::string n = tidy(strip_tags(name));
    std::string ne = enc(cp_prefix(n, kMaxNameChars), kMaxWire / 4);
    std::string te = enc(cp_prefix(t, kMaxChars), kMaxWire - ne.size() - 1);
    if (te.empty())
        return {};
    return ne + "|" + te;
}

// Decodes a field body. The receiver re-applies every bound, so a malformed or oversized field from
// any sender can neither inject control characters nor outgrow the limits.
inline bool parse(std::string_view body, Sub &out)
{
    const size_t bar = body.find('|');
    if (bar == std::string_view::npos || body.size() > kMaxWire)
        return false;
    const std::string n = tidy(dec(body.substr(0, bar)));
    const std::string t = tidy(dec(body.substr(bar + 1)));
    if (t.empty())
        return false;
    out.name = std::string(cp_prefix(n, kMaxNameChars));
    out.text = std::string(cp_prefix(t, kMaxChars));
    return true;
}

// Toast text: the speaker, then the line.
inline std::string toast(const Sub &s)
{
    return s.name.empty() ? s.text : s.name + ": " + s.text;
}

// How long a toast stays when nothing ends it earlier: reading time for the text, bounded.
inline double ttl_s(const Sub &s)
{
    const double t = 2.0 + 0.07 * static_cast<double>(cp_count(s.text));
    return std::clamp(t, 3.0, 14.0);
}

// Host: whether a text read from the subtitle widget belongs to the line that just started. The widget
// keeps showing the previous line until it is replaced, so an identical text is stale until the line
// has run for a moment.
inline bool fresh(std::string_view text, std::string_view prev, double age)
{
    return !text.empty() && (text != prev || age >= kStaleAge);
}

// Host: whether to keep polling for the text of a line that started `age` seconds ago.
inline bool keep_looking(double age)
{
    return age < kLateWindow;
}

// Receiver: a repeated entry for the line that is already playing carries only the text, which
// arrives after the voice because the host's widget updates a little after the audio starts.
inline bool late_only(bool hasCur, bool sameLine, double sinceStart, double window)
{
    return hasCur && sameLine && sinceStart >= 0 && sinceStart < window;
}

// Receiver: whether an entry that carries text only adds the text. That holds while the NPC is still
// playing that very line, however late the entry arrives, and otherwise within the repeat window.
inline bool text_only(bool playingSame, bool hasCur, bool sameLine, double sinceStart, double window)
{
    return playingSame || late_only(hasCur, sameLine, sinceStart, window);
}
} // namespace wsub
