#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "nola_fs.h"
#include "nola_loglevel.h"
#include "nola_utf.h"

namespace nola::log
{

/// Parsed early boot flags read directly from flags.txt before flags_poll().
struct BootLogFlags
{
    int64_t keep = 20;
    int64_t ue4ss_all = 0;
    int64_t async = 1;
    int64_t scrub = 1;
};

/// Parse `logkeep`, `logue4ssall`, `logasync`, and `logscrub` from raw flags.txt text.
inline BootLogFlags parse_boot_log_flags(std::string_view text)
{
    BootLogFlags out;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos)
            nl = text.size();
        std::string_view ln = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t'))
            ln.remove_suffix(1);
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t'))
            ln.remove_prefix(1);
        if (ln.empty() || ln.front() == '#' || ln.front() == ';')
            continue;
        size_t cmt = ln.find('#');
        if (cmt != std::string_view::npos)
            ln = ln.substr(0, cmt);
        size_t eq = ln.find('=');
        if (eq == std::string_view::npos)
            continue;
        std::string_view k = ln.substr(0, eq);
        std::string_view v = ln.substr(eq + 1);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t'))
            k.remove_suffix(1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
            v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
            v.remove_suffix(1);
        if (v.empty())
            continue;
        char *endp = nullptr;
        long long n = std::strtoll(std::string(v).c_str(), &endp, 10);
        if (!endp || *endp != '\0')
            continue;
        if (k == "logkeep")
            out.keep = n;
        else if (k == "logue4ssall")
            out.ue4ss_all = n;
        else if (k == "logasync")
            out.async = n;
        else if (k == "logscrub")
            out.scrub = n;
    }
    return out;
}

/// Immutable worker-side secret lookup table: pre-lowercased entries >= 4 chars sorted longest-first per lead byte.
struct SecretTable
{
    struct Bucket
    {
        uint16_t start = 0;
        uint16_t count = 0;
    };

    std::vector<std::string> entries;
    std::array<Bucket, 256> idx{};

    static unsigned char ascii_lower(unsigned char c)
    {
        return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + 32) : c;
    }

    static std::string normalize_secret(std::string_view raw)
    {
        while (!raw.empty() &&
               (raw.front() == ' ' || raw.front() == '\t' || raw.front() == '\r' || raw.front() == '\n'))
            raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '\r' || raw.back() == '\n'))
            raw.remove_suffix(1);
        if (raw.size() < 4)
            return {};
        std::string out;
        out.reserve(raw.size());
        for (unsigned char c : raw)
            out.push_back(static_cast<char>(ascii_lower(c)));
        return out;
    }

    /// Generic words that a LAN peer can use as a machine name: registering them would blank ordinary log text, and a
    /// PC genuinely named like this is simply left unredacted. Input is already normalized (lower-case).
    static bool is_stop_word(std::string_view norm)
    {
        static constexpr std::string_view kStop[] = {"host",  "client", "server",  "localhost", "player", "admin",
                                                     "guest", "user",   "desktop", "laptop",    "none",   "unknown"};
        for (auto w : kStop)
        {
            if (norm == w)
                return true;
        }
        return false;
    }

    /// Reduce a peer address (`name`, `name:port`, `[name]:port`) to the bare host name worth redacting. IP literals
    /// (the IPv4/IPv6 steps of the scrubber already handle those) and loopback names yield an empty string.
    static std::string peer_host_name(std::string_view addr)
    {
        while (!addr.empty() && (addr.front() == ' ' || addr.front() == '\t'))
            addr.remove_prefix(1);
        while (!addr.empty() &&
               (addr.back() == ' ' || addr.back() == '\t' || addr.back() == '\r' || addr.back() == '\n'))
            addr.remove_suffix(1);
        if (addr.empty())
            return {};
        if (addr.front() == '[')
        {
            const size_t close = addr.find(']');
            if (close == std::string_view::npos)
                return {};
            addr = addr.substr(1, close - 1);
        }
        const size_t colon = addr.find(':');
        if (colon != std::string_view::npos)
        {
            if (addr.find(':', colon + 1) != std::string_view::npos)
                return {};
            addr = addr.substr(0, colon);
        }
        bool numeric = !addr.empty();
        for (char c : addr)
        {
            if (!((c >= '0' && c <= '9') || c == '.'))
            {
                numeric = false;
                break;
            }
        }
        if (numeric)
            return {};
        std::string out = normalize_secret(addr);
        if (out == "localhost")
            return {};
        return out;
    }

    void rebuild(const std::vector<std::string> &raw)
    {
        entries.clear();
        idx.fill(Bucket{});
        entries.reserve(raw.size());
        for (const auto &s : raw)
        {
            std::string n = normalize_secret(s);
            if (!n.empty())
                entries.push_back(std::move(n));
        }
        std::sort(entries.begin(), entries.end(), [](const std::string &a, const std::string &b) {
            const unsigned char fa = static_cast<unsigned char>(a[0]);
            const unsigned char fb = static_cast<unsigned char>(b[0]);
            if (fa != fb)
                return fa < fb;
            if (a.size() != b.size())
                return a.size() > b.size();
            return a < b;
        });
        entries.erase(std::unique(entries.begin(), entries.end()), entries.end());
        size_t i = 0;
        while (i < entries.size())
        {
            const unsigned char b = static_cast<unsigned char>(entries[i][0]);
            const size_t start = i;
            while (i < entries.size() && static_cast<unsigned char>(entries[i][0]) == b)
                ++i;
            idx[b] = {static_cast<uint16_t>(start), static_cast<uint16_t>(i - start)};
        }
    }
};

namespace scrub_detail
{
inline unsigned char lo(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'A' && u <= 'Z') ? static_cast<unsigned char>(u + 32) : u;
}

inline bool is_word(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_';
}

inline bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

inline bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline bool is_key_ch(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' || u == '.' ||
           u == '-';
}

inline bool is_email_local(char c)
{
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '.' || u == '_' ||
           u == '%' || u == '+' || u == '-';
}

inline bool icase_prefix(std::string_view s, size_t pos, std::string_view lit)
{
    if (pos + lit.size() > s.size())
        return false;
    for (size_t k = 0; k < lit.size(); ++k)
    {
        if (lo(s[pos + k]) != lo(lit[k]))
            return false;
    }
    return true;
}

inline bool is_short_numeric(std::string_view s)
{
    if (s.empty() || s.size() > 7)
        return false;
    int dots = 0;
    bool hasDigit = false;
    for (size_t i = 0; i < s.size(); ++i)
    {
        const char c = s[i];
        if (is_digit(c))
            hasDigit = true;
        else if (c == '.' && ++dots <= 1)
            continue;
        else if ((c == '-' || c == '+') && i == 0)
            continue;
        else
            return false;
    }
    return hasDigit;
}

inline bool match_ipv4(std::string_view s, size_t pos, size_t &endOut, int (&oct)[4])
{
    size_t p = pos;
    for (int k = 0; k < 4; ++k)
    {
        if (k > 0)
        {
            if (p >= s.size() || s[p] != '.')
                return false;
            ++p;
        }
        if (p >= s.size() || !is_digit(s[p]))
            return false;
        const size_t d0 = p;
        int val = 0;
        while (p < s.size() && is_digit(s[p]) && (p - d0) < 4)
            val = val * 10 + (s[p++] - '0');
        const size_t dlen = p - d0;
        if (dlen == 0 || dlen > 3 || (dlen > 1 && s[d0] == '0') || val > 255)
            return false;
        oct[k] = val;
    }
    if (p < s.size() && (is_word(s[p]) || s[p] == '.'))
        return false;
    endOut = p;
    return true;
}

inline bool match_ipv6(std::string_view s, size_t pos, size_t &endOut, bool &preserved)
{
    const bool bracketed = (s[pos] == '[');
    size_t p = bracketed ? pos + 1 : pos;
    const size_t start = p;
    int colons = 0;
    bool dbl = false;
    int hexCnt = 0;
    int grpHex = 0;
    while (p < s.size())
    {
        const char c = s[p];
        if (is_hex(c))
        {
            ++hexCnt;
            if (++grpHex > 4)
                return false;
            ++p;
        }
        else if (c == ':')
        {
            ++colons;
            grpHex = 0;
            if (p + 1 < s.size() && s[p + 1] == ':')
            {
                if (dbl || (p + 2 < s.size() && s[p + 2] == ':'))
                    return false;
                dbl = true;
                ++colons;
                p += 2;
            }
            else
            {
                ++p;
            }
        }
        else if (c == '.')
        {
            if (colons < 2)
                return false;
            grpHex = 0;
            ++p;
        }
        else if (c == '%')
        {
            if (!dbl && colons < 3)
                return false;
            ++p;
            const size_t z0 = p;
            while (p < s.size() && (is_word(s[p]) || s[p] == '.' || s[p] == '-'))
                ++p;
            if (p == z0)
                return false;
            break;
        }
        else
        {
            break;
        }
    }
    if (!dbl && colons < 3)
        return false;
    if (p <= start || (hexCnt == 0 && !dbl))
        return false;
    const std::string_view core = s.substr(start, p - start);
    if (bracketed)
    {
        if (p >= s.size() || s[p] != ']')
            return false;
        ++p;
    }
    else if (p < s.size() && (is_word(s[p]) || s[p] == ':'))
    {
        return false;
    }
    preserved = (core == "::1" || core == "::");
    endOut = p;
    return true;
}

inline bool match_email(std::string_view s, size_t pos, size_t &endOut)
{
    size_t p = pos;
    bool hasAlnum = false;
    while (p < s.size() && (p - pos) < 64 && is_email_local(s[p]))
    {
        if (is_word(s[p]) && s[p] != '_')
            hasAlnum = true;
        ++p;
    }
    if (!hasAlnum || p == pos || p >= s.size() || s[p] != '@')
        return false;
    ++p;
    const size_t domStart = p;
    size_t lastDot = std::string_view::npos;
    size_t lblLen = 0;
    while (p < s.size() && (p - domStart) < 128)
    {
        const char c = s[p];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')
        {
            ++lblLen;
            ++p;
        }
        else if (c == '.')
        {
            if (lblLen == 0)
                return false;
            lastDot = p;
            lblLen = 0;
            ++p;
        }
        else
        {
            break;
        }
    }
    if (lastDot == std::string_view::npos || lblLen < 2)
        return false;
    for (size_t k = lastDot + 1; k < p; ++k)
    {
        const unsigned char u = static_cast<unsigned char>(s[k]);
        if (!((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')))
            return false;
    }
    if (p < s.size() && (is_word(s[p]) || s[p] == '.'))
        return false;
    endOut = p;
    return true;
}

inline bool match_jwt(std::string_view s, size_t pos, size_t &endOut)
{
    if (pos + 12 > s.size() || s.substr(pos, 3) != "eyJ")
        return false;
    auto is_b64u = [](char c) {
        const unsigned char u = static_cast<unsigned char>(c);
        return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' || u == '-';
    };
    size_t p = pos;
    for (int seg = 0; seg < 3; ++seg)
    {
        if (seg > 0)
        {
            if (p >= s.size() || s[p] != '.')
                return false;
            ++p;
        }
        const size_t s0 = p;
        while (p < s.size() && is_b64u(s[p]))
            ++p;
        if (p - s0 < 4)
            return false;
    }
    if (p < s.size() && (is_b64u(s[p]) || s[p] == '.'))
        return false;
    endOut = p;
    return true;
}

inline void scrub_span(std::string_view s, std::string_view key, bool quoted, const SecretTable &st, std::string &out)
{
    if (s.empty())
        return;
    if (is_short_numeric(s))
    {
        out.append(s);
        return;
    }
    const bool keyIsVer =
        (key == "ver" || key == "version" || key == "build" || key == "sdk" || key == "appver" || key == "wire");

    size_t i = 0;
    while (i < s.size())
    {
        const char c = s[i];

        // 1. \Users\<user>, \\Users\\<user>, /Users/<user>
        if (c == '\\' || c == '/')
        {
            const bool escBslash = (c == '\\' && i + 1 < s.size() && s[i + 1] == '\\');
            const size_t sep1Len = escBslash ? 2 : 1;
            const size_t uPos = i + sep1Len;
            if (icase_prefix(s, uPos, "users"))
            {
                const size_t afterUsers = uPos + 5;
                size_t sep2Len = 0;
                if (afterUsers < s.size() && (s[afterUsers] == '\\' || s[afterUsers] == '/'))
                    sep2Len = (s[afterUsers] == '\\' && afterUsers + 1 < s.size() && s[afterUsers + 1] == '\\') ? 2 : 1;
                if (sep2Len > 0)
                {
                    const size_t nameStart = afterUsers + sep2Len;
                    if (nameStart < s.size() && s[nameStart] != '\\' && s[nameStart] != '/' && s[nameStart] != '"' &&
                        s[nameStart] != '\r' && s[nameStart] != '\n')
                    {
                        size_t nameEnd = nameStart;
                        // Look ahead for a path separator to support spaced usernames like "Alice Smith".
                        size_t nextSep = std::string_view::npos;
                        const size_t lim = (std::min)(s.size(), nameStart + 64);
                        for (size_t k = nameStart; k < lim; ++k)
                        {
                            const char ch = s[k];
                            if (ch == '\\' || ch == '/')
                            {
                                nextSep = k;
                                break;
                            }
                            if (ch == '"' || ch == '\r' || ch == '\n' || ch == '\t' || ch == '=' || ch == ';')
                                break;
                        }
                        if (nextSep != std::string_view::npos)
                        {
                            nameEnd = nextSep;
                        }
                        else if (quoted)
                        {
                            while (nameEnd < s.size() && s[nameEnd] != '\\' && s[nameEnd] != '/' && s[nameEnd] != '"' &&
                                   s[nameEnd] != '\r' && s[nameEnd] != '\n')
                                ++nameEnd;
                        }
                        else
                        {
                            while (nameEnd < s.size() && s[nameEnd] != '\\' && s[nameEnd] != '/' && s[nameEnd] != ' ' &&
                                   s[nameEnd] != '\t' && s[nameEnd] != '"' && s[nameEnd] != '\r' &&
                                   s[nameEnd] != '\n' && s[nameEnd] != ',' && s[nameEnd] != ';' && s[nameEnd] != ')')
                                ++nameEnd;
                        }
                        if (nameEnd > nameStart)
                        {
                            out.append(s.substr(i, sep1Len + 5 + sep2Len));
                            out.append("<user>");
                            i = nameEnd;
                            continue;
                        }
                    }
                }
            }
        }

        // 2. OneDrive - <org>
        if ((c == 'O' || c == 'o') && (i == 0 || !is_word(s[i - 1])) && icase_prefix(s, i, "onedrive - "))
        {
            size_t end = i + 11;
            while (end < s.size() && s[end] != '\\' && s[end] != '/' && s[end] != '"' && s[end] != '\r' &&
                   s[end] != '\n' && s[end] != '\t' && s[end] != ';')
                ++end;
            out.append("OneDrive - <org>");
            i = end;
            continue;
        }

        // 3. UNC paths: \\HOST\share, \\\\HOST\\share, //HOST/share (not after ':')
        if ((c == '\\' || c == '/') && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '(' ||
                                        s[i - 1] == '[' || s[i - 1] == '\'' || s[i - 1] == '"'))
        {
            size_t pfxLen = 0;
            if (c == '\\' && i + 3 < s.size() && s[i + 1] == '\\' && s[i + 2] == '\\' && s[i + 3] == '\\')
                pfxLen = 4;
            else if (c == '\\' && i + 1 < s.size() && s[i + 1] == '\\')
                pfxLen = 2;
            else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/')
                pfxLen = 2;
            if (pfxLen > 0)
            {
                const size_t hStart = i + pfxLen;
                if (hStart < s.size() && is_word(s[hStart]) && s[hStart] != '_')
                {
                    size_t hEnd = hStart;
                    while (hEnd < s.size() && (hEnd - hStart) < 63 &&
                           (is_word(s[hEnd]) || s[hEnd] == '-' || s[hEnd] == '.'))
                        ++hEnd;
                    size_t sepLen = 0;
                    if (hEnd < s.size() && s[hEnd] == c)
                        sepLen = (c == '\\' && pfxLen == 4 && hEnd + 1 < s.size() && s[hEnd + 1] == '\\') ? 2 : 1;
                    if (sepLen > 0 && hEnd + sepLen < s.size())
                    {
                        const char sh = s[hEnd + sepLen];
                        if (is_word(sh) || sh == '$' || sh == '-' || sh == '.')
                        {
                            out.append(s.substr(i, pfxLen));
                            out.append("<host>");
                            out.append(s.substr(hEnd, sepLen));
                            i = hEnd + sepLen;
                            continue;
                        }
                    }
                }
            }
        }

        // 4. Bearer <token> or standalone JWT
        if ((c == 'B' || c == 'b') && (i == 0 || !is_word(s[i - 1])) && icase_prefix(s, i, "bearer "))
        {
            size_t p = i + 7;
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t'))
                ++p;
            const size_t t0 = p;
            while (p < s.size())
            {
                const unsigned char u = static_cast<unsigned char>(s[p]);
                if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '.' ||
                    u == '_' || u == '~' || u == '+' || u == '/' || u == '=' || u == '-')
                    ++p;
                else
                    break;
            }
            if (p - t0 >= 8)
            {
                out.append("Bearer <token>");
                i = p;
                continue;
            }
        }
        if (c == 'e' && (i == 0 || !is_word(s[i - 1])))
        {
            size_t jEnd = 0;
            if (match_jwt(s, i, jEnd))
            {
                out.append("<token>");
                i = jEnd;
                continue;
            }
        }

        // 5. SteamID3: [U:1:<digits>]
        if (c == '[' && i + 6 < s.size() && s.substr(i, 5) == "[U:1:")
        {
            size_t p = i + 5;
            while (p < s.size() && is_digit(s[p]))
                ++p;
            if (p > i + 5 && p < s.size() && s[p] == ']')
            {
                out.append("<steamid>");
                i = p + 1;
                continue;
            }
        }

        // 6. Email
        if (is_email_local(c) && (i == 0 || !is_email_local(s[i - 1])))
        {
            size_t eEnd = 0;
            if (match_email(s, i, eEnd))
            {
                out.append("<email>");
                i = eEnd;
                continue;
            }
        }

        // 7. IPv6 (bracketed or bare; preserve ::1 and ::)
        if ((c == '[' || is_hex(c) || c == ':') && (i == 0 || (!is_word(s[i - 1]) && s[i - 1] != ':')))
        {
            size_t v6End = 0;
            bool preserved = false;
            if (match_ipv6(s, i, v6End, preserved))
            {
                if (preserved)
                    out.append(s.substr(i, v6End - i));
                else
                    out.append(c == '[' ? "[<ipv6>]" : "<ipv6>");
                i = v6End;
                continue;
            }
        }

        // 8. EOS hex PUID (exact 32 hex), SteamID64, LobbyID, IPv4
        // Skip diagnostic non-PII 32-hex IDs (`cid`, `guid`, `md5`, etc.) and require EOS `0002` prefix unless
        // under an explicit peer/identity key.
        const bool keyIsDiagHex = (key == "guid" || key == "hguid" || key == "save" || key == "cid" ||
                                   key == "host_cid" || key == "base_cid" || key == "want_cid" || key == "md5" ||
                                   key == "build_md5" || key == "hash" || key == "digest");
        const bool keyIsPeerHex =
            (key == "puid" || key == "peer" || key == "host" || key == "self" || key == "owner" || key == "member");
        if (!keyIsDiagHex && is_hex(c) && (i == 0 || !is_word(s[i - 1])))
        {
            if (i + 32 <= s.size() && (keyIsPeerHex || s.substr(i, 4) == "0002"))
            {
                bool allHex = true;
                for (size_t k = 0; k < 32; ++k)
                {
                    if (!is_hex(s[i + k]))
                    {
                        allHex = false;
                        break;
                    }
                }
                if (allHex && (i + 32 == s.size() || !is_word(s[i + 32])))
                {
                    out.append("<puid>");
                    i += 32;
                    continue;
                }
            }
        }
        if (is_digit(c) && (i == 0 || !is_word(s[i - 1])))
        {
            size_t dEnd = i;
            while (dEnd < s.size() && is_digit(s[dEnd]))
                ++dEnd;
            const size_t dlen = dEnd - i;
            if (dEnd == s.size() || !is_word(s[dEnd]))
            {
                if (dlen == 17 && s.substr(i, 7) == "7656119")
                {
                    out.append("<steamid>");
                    i = dEnd;
                    continue;
                }
                if (dlen == 18 && s.substr(i, 8) == "10977524")
                {
                    out.append("<lobby>");
                    i = dEnd;
                    continue;
                }
            }
            if (!keyIsVer && (i == 0 || s[i - 1] != '.'))
            {
                size_t ipEnd = 0;
                int oct[4]{};
                if (match_ipv4(s, i, ipEnd, oct))
                {
                    const bool keep = (oct[0] == 127) || (oct[0] == 0 && oct[1] == 0 && oct[2] == 0 && oct[3] == 0) ||
                                      (oct[0] == 255 && oct[1] == 255 && oct[2] == 255 && oct[3] == 255);
                    if (keep)
                    {
                        out.append(s.substr(i, ipEnd - i));
                    }
                    else
                    {
                        const bool isLan = (oct[0] == 10) || (oct[0] == 172 && oct[1] >= 16 && oct[1] <= 31) ||
                                           (oct[0] == 192 && oct[1] == 168) ||
                                           (oct[0] == 100 && oct[1] >= 64 && oct[1] <= 127) ||
                                           (oct[0] == 169 && oct[1] == 254);
                        out.append(isLan ? "<lan_ip>" : "<pub_ip>");
                    }
                    i = ipEnd;
                    continue;
                }
            }
        }

        // 9. Runtime secret table (case-insensitive word-boundary match, >= 4 chars, longest-first)
        if (!st.entries.empty() && (i == 0 || !is_word(s[i - 1])))
        {
            const auto b = st.idx[lo(c)];
            if (b.count > 0)
            {
                bool matched = false;
                for (uint16_t k = 0; k < b.count; ++k)
                {
                    const std::string &sec = st.entries[b.start + k];
                    if (i + sec.size() <= s.size() && (i + sec.size() == s.size() || !is_word(s[i + sec.size()])) &&
                        icase_prefix(s, i, sec))
                    {
                        out.append("<name>");
                        i += sec.size();
                        matched = true;
                        break;
                    }
                }
                if (matched)
                    continue;
            }
        }

        out.push_back(c);
        ++i;
    }
}

inline bool is_tier1_name_key(std::string_view k)
{
    return k == "user" || k == "name" || k == "nick" || k == "disc_name" || k == "host_name";
}

inline bool is_private_flag_key(std::string_view k)
{
    return k == "coopsavedir" || k == "eospeers" || k == "netpeer" || k == "steampeers" || k == "steamtag";
}

inline bool try_parse_kv_key(std::string_view line, size_t pos, size_t &eqOut)
{
    size_t p = pos;
    while (p < line.size() && is_key_ch(line[p]))
        ++p;
    if (p > pos && p < line.size() && line[p] == '=')
    {
        eqOut = p;
        return true;
    }
    return false;
}
} // namespace scrub_detail

/// Single-pass two-tier logfmt PII scrubber. Preserves `[ts] [NOLA:role] [LVL] event.name` and every `key=` verbatim.
inline std::string scrub_line(std::string_view line, const SecretTable &st)
{
    using namespace scrub_detail;
    std::string out;
    out.reserve(line.size() + 16);

    size_t pos = 0;
    // Copy leading bracketed tags: optional [YYYY-MM-DD HH:MM:SS.mmm], [NOLA:role], [LVL]
    while (pos < line.size() && line[pos] == '[')
    {
        size_t close = line.find(']', pos + 1);
        if (close == std::string_view::npos)
            break;
        // Stop if this is a SteamID3 token [U:1:...] rather than a prefix tag
        if (line.substr(pos, 5) == "[U:1:")
            break;
        size_t next = close + 1;
        while (next < line.size() && line[next] == ' ')
            ++next;
        out.append(line.substr(pos, next - pos));
        pos = next;
    }

    // Copy clean leading event name (e.g., `steam.ready`, `boot.log_file`) verbatim if it has no '=' / path / email
    if (pos < line.size())
    {
        size_t sp = pos;
        while (sp < line.size() && line[sp] != ' ' && line[sp] != '\t')
            ++sp;
        std::string_view tok = line.substr(pos, sp - pos);
        bool cleanEv = !tok.empty() && ((tok[0] >= 'a' && tok[0] <= 'z') || (tok[0] >= 'A' && tok[0] <= 'Z'));
        for (char c : tok)
        {
            if (!is_key_ch(c))
            {
                cleanEv = false;
                break;
            }
        }
        if (cleanEv)
        {
            out.append(tok);
            pos = sp;
        }
    }

    // Scan remaining logfmt `key=value` pairs and prose spans
    while (pos < line.size())
    {
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
            out.push_back(line[pos++]);
        if (pos >= line.size())
            break;

        size_t eq = 0;
        if (try_parse_kv_key(line, pos, eq))
        {
            const std::string_view key = line.substr(pos, eq - pos);
            out.append(key);
            out.push_back('=');
            pos = eq + 1;

            bool quoted = false;
            size_t valStart = pos;
            size_t valEnd = pos;
            if (pos < line.size() && line[pos] == '"')
            {
                quoted = true;
                valStart = pos + 1;
                size_t p = valStart;
                while (p < line.size())
                {
                    if (line[p] == '\\' && p + 1 < line.size())
                    {
                        p += 2;
                        continue;
                    }
                    if (line[p] == '"')
                        break;
                    ++p;
                }
                valEnd = p;
                pos = (p < line.size() && line[p] == '"') ? p + 1 : p;
            }
            else
            {
                while (valEnd < line.size() && line[valEnd] != ' ' && line[valEnd] != '\t')
                    ++valEnd;
                // Keep unquoted user-profile paths with spaces (e.g. `p=C:/Users/Alice Smith/Docs`) in one span.
                for (;;)
                {
                    if (valEnd >= line.size() || (line[valEnd] != ' ' && line[valEnd] != '\t'))
                        break;
                    const std::string_view cur = line.substr(valStart, valEnd - valStart);
                    bool hasUsers = false;
                    for (size_t k = 0; k + 7 <= cur.size(); ++k)
                    {
                        if ((cur[k] == '\\' || cur[k] == '/') && icase_prefix(cur, k + 1, "users") &&
                            (cur[k + 6] == '\\' || cur[k + 6] == '/'))
                        {
                            // Skip escaped 2nd backslash (`\\Users\\`) before checking for trailing slash.
                            const size_t afterSep2 =
                                (cur[k + 6] == '\\' && k + 7 < cur.size() && cur[k + 7] == '\\') ? (k + 8) : (k + 7);
                            if (cur.find_first_of("\\/", afterSep2) == std::string_view::npos)
                                hasUsers = true;
                        }
                    }
                    if (!hasUsers)
                        break;
                    size_t nxt = valEnd;
                    while (nxt < line.size() && (line[nxt] == ' ' || line[nxt] == '\t'))
                        ++nxt;
                    size_t nextEq = 0;
                    if (nxt >= line.size() || try_parse_kv_key(line, nxt, nextEq))
                        break;
                    // Look ahead within 64 chars for a path separator before any '=' or tab
                    size_t slashPos = std::string_view::npos;
                    const size_t lim = (std::min)(line.size(), nxt + 64);
                    for (size_t k = nxt; k < lim; ++k)
                    {
                        if (line[k] == '\\' || line[k] == '/')
                        {
                            slashPos = k;
                            break;
                        }
                        if (line[k] == '=' || line[k] == '\t' || line[k] == '"')
                            break;
                    }
                    if (slashPos == std::string_view::npos)
                        break;
                    valEnd = slashPos + 1;
                    while (valEnd < line.size() && line[valEnd] != ' ' && line[valEnd] != '\t')
                        ++valEnd;
                }
                pos = valEnd;
            }
            const std::string_view val = line.substr(valStart, valEnd - valStart);

            if (is_tier1_name_key(key))
            {
                if (quoted)
                    out.push_back('"');
                if (!val.empty())
                    out.append("<name>");
                if (quoted)
                    out.push_back('"');
            }
            else if (key == "token")
            {
                if (quoted)
                    out.push_back('"');
                if (!val.empty())
                    out.append("<token>");
                if (quoted)
                    out.push_back('"');
            }
            else if (key == "lobby" && val.size() >= 8 &&
                     std::all_of(val.begin(), val.end(), [](char ch) { return is_digit(ch); }))
            {
                if (quoted)
                    out.push_back('"');
                out.append("<lobby>");
                if (quoted)
                    out.push_back('"');
            }
            else if (key == "puid" && val.size() >= 16 &&
                     std::all_of(val.begin(), val.end(), [](char ch) { return is_hex(ch); }))
            {
                if (quoted)
                    out.push_back('"');
                out.append("<puid>");
                if (quoted)
                    out.push_back('"');
            }
            else if (is_private_flag_key(key) && !val.empty() && val != "<redacted>")
            {
                if (quoted)
                    out.push_back('"');
                out.append("<redacted>");
                if (quoted)
                    out.push_back('"');
            }
            else
            {
                if (quoted)
                    out.push_back('"');
                scrub_span(val, key, quoted, st, out);
                if (quoted)
                    out.push_back('"');
            }
        }
        else
        {
            // Collect contiguous prose until next space-delimited `key=` or end of line so spaced names/paths stay
            // intact
            const size_t proseStart = pos;
            size_t p = pos;
            while (p < line.size())
            {
                if (line[p] == '"')
                {
                    ++p;
                    while (p < line.size())
                    {
                        if (line[p] == '\\' && p + 1 < line.size())
                        {
                            p += 2;
                            continue;
                        }
                        if (line[p] == '"')
                        {
                            ++p;
                            break;
                        }
                        ++p;
                    }
                    continue;
                }
                if (line[p] == ' ' || line[p] == '\t')
                {
                    size_t nxt = p;
                    while (nxt < line.size() && (line[nxt] == ' ' || line[nxt] == '\t'))
                        ++nxt;
                    size_t nextEq = 0;
                    if (nxt < line.size() && try_parse_kv_key(line, nxt, nextEq))
                        break;
                    p = nxt;
                    continue;
                }
                ++p;
            }
            scrub_span(line.substr(proseStart, p - proseStart), {}, false, st, out);
            pos = p;
        }
    }
    return out;
}

namespace detail
{
inline std::wstring ensure_trailing_sep(std::wstring p)
{
    if (!p.empty() && p.back() != L'\\' && p.back() != L'/')
        p.push_back(L'\\');
    return p;
}

inline std::wstring get_env_w(const wchar_t *name)
{
    wchar_t buf[1024] = {};
    DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)std::size(buf));
    if (n == 0 || n >= std::size(buf))
        return {};
    return std::wstring(buf, n);
}

inline void create_dir_tree(const std::wstring &dir)
{
    if (dir.empty())
        return;
    std::wstring cur;
    cur.reserve(dir.size());
    size_t i = 0;
    if (dir.size() >= 2 && dir[1] == L':')
    {
        cur.assign(dir, 0, 2);
        i = 2;
        if (i < dir.size() && (dir[i] == L'\\' || dir[i] == L'/'))
        {
            cur.push_back(L'\\');
            ++i;
        }
    }
    else if (dir.size() >= 2 && dir[0] == L'\\' && dir[1] == L'\\')
    {
        size_t s = dir.find(L'\\', 2);
        if (s != std::wstring::npos)
            s = dir.find(L'\\', s + 1);
        if (s == std::wstring::npos)
            return;
        cur.assign(dir, 0, s + 1);
        i = s + 1;
    }
    while (i < dir.size())
    {
        size_t nxt = dir.find_first_of(L"\\/", i);
        if (nxt == std::wstring::npos)
            nxt = dir.size();
        if (nxt > i)
        {
            if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/')
                cur.push_back(L'\\');
            cur.append(dir, i, nxt - i);
            CreateDirectoryW(cur.c_str(), nullptr);
        }
        i = nxt + 1;
    }
}

inline std::wstring module_dir_w(HMODULE mod)
{
    wchar_t b[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(mod, b, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return {};
    std::wstring s(b, n);
    size_t p = s.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? std::wstring{} : s.substr(0, p + 1);
}

inline std::string make_hex_id()
{
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    uint64_t x = static_cast<uint64_t>(qpc.QuadPart) ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 32) ^
                 (static_cast<uint64_t>(GetCurrentThreadId()) << 16) ^ GetTickCount64();
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x = x ^ (x >> 31);
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(x));
    return std::string(buf);
}

inline std::wstring parent_dir_w(const std::wstring &filePath)
{
    size_t p = filePath.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? std::wstring{} : filePath.substr(0, p + 1);
}

inline std::wstring file_name_w(const std::wstring &filePath)
{
    size_t p = filePath.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? filePath : filePath.substr(p + 1);
}

inline void format_ts(const SYSTEMTIME &st, std::string &dst)
{
    char ts[32];
    int n = std::snprintf(ts, sizeof ts, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] ", (unsigned)st.wYear,
                          (unsigned)st.wMonth, (unsigned)st.wDay, (unsigned)st.wHour, (unsigned)st.wMinute,
                          (unsigned)st.wSecond, (unsigned)st.wMilliseconds);
    if (n > 0)
        dst.append(ts, static_cast<size_t>(n));
}

inline bool equal_icase_w(const std::wstring &a, const std::wstring &b)
{
    return a.size() == b.size() &&
           CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

struct LogEntryInfo
{
    std::wstring path;
    std::wstring name;
    uint64_t mtime = 0;
};

/// Remove old `nola-*.log` files in `dir`, retaining at most `keep` total session logs (never deleting `activePath`).
inline void prune_old_logs(const std::wstring &dir, int64_t keep, const std::wstring &activePath)
{
    if (keep <= 0 || dir.empty())
        return;
    std::wstring d = ensure_trailing_sep(dir);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((d + L"nola-*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    std::vector<LogEntryInfo> others;
    std::wstring activeName = file_name_w(activePath);
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm(fd.cFileName);
        if (equal_icase_w(nm, activeName) || equal_icase_w(nm, L"nola.log"))
            continue;
        uint64_t mt =
            (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        others.push_back({d + nm, nm, mt});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    const size_t maxOthers = static_cast<size_t>(keep > 1 ? keep - 1 : 0);
    if (others.size() <= maxOthers)
        return;
    std::sort(others.begin(), others.end(), [](const LogEntryInfo &a, const LogEntryInfo &b) {
        if (a.mtime != b.mtime)
            return a.mtime > b.mtime;
        return a.name > b.name;
    });
    for (size_t i = maxOthers; i < others.size(); ++i)
        DeleteFileW(others[i].path.c_str());
}

/// Remove old `nola_report_*.txt` files in `dir`, retaining at most `keep` total reports (never deleting `activePath`).
inline void prune_old_reports(const std::wstring &dir, int64_t keep, const std::wstring &activePath)
{
    if (keep <= 0 || dir.empty())
        return;
    std::wstring d = ensure_trailing_sep(dir);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((d + L"nola_report_*.txt").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    std::vector<LogEntryInfo> others;
    std::wstring activeName = file_name_w(activePath);
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm(fd.cFileName);
        if (equal_icase_w(nm, activeName))
            continue;
        uint64_t mt =
            (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        others.push_back({d + nm, nm, mt});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    const size_t maxOthers = static_cast<size_t>(keep > 1 ? keep - 1 : 0);
    if (others.size() <= maxOthers)
        return;
    std::sort(others.begin(), others.end(), [](const LogEntryInfo &a, const LogEntryInfo &b) {
        if (a.mtime != b.mtime)
            return a.mtime > b.mtime;
        return a.name > b.name;
    });
    for (size_t i = maxOthers; i < others.size(); ++i)
        DeleteFileW(others[i].path.c_str());
}

inline HANDLE open_append_handle(const std::wstring &path, DWORD *errOut = nullptr)
{
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (errOut)
        *errOut = (h == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
    return h;
}
} // namespace detail

struct LogConfig
{
    std::wstring primary_dir;
    std::wstring fallback_dir;
    std::string session_id;
    int64_t keep = 20;
    bool respect_env_override = true;
};

/// Outcome of one support-report write. `first` marks the first attempt for a request (the immediate file), `last`
/// the final one (the delayed rewrite, or the shutdown flush); a request whose delay already elapsed is written once
/// as first+last. `newly_saved` is true for the first successful write of the request; `shutdown` marks writes made by
/// stop_and_flush, where nothing can be shown to the player any more.
struct ReportEvent
{
    std::wstring path;
    bool ok = false;
    bool first = false;
    bool last = false;
    bool newly_saved = false;
    bool shutdown = false;
};

/// Which part of the redaction table a name is kept in. Trusted names (OS account, Steam/EOS personas, configured
/// peers) are reserved; LAN names come from the network and live in a small bounded tier that cannot crowd them out.
enum class SecretTier : uint8_t
{
    Trusted,
    Lan
};

struct SinkCallbacks
{
    std::function<void(nola::LogLevel, const std::string &)> ue4ss_out;
    std::function<bool()> async_enabled;
    std::function<bool()> ue4ss_all_enabled;
    std::function<void(uint32_t qsz)> on_q_depth;
    std::function<void(uint64_t count, uint64_t max_us)> on_sent;
    std::function<void()> on_drop;
    std::function<std::string()> role_fn;
    std::function<void(const ReportEvent &)> on_report;
};

/// Batched async persistent UTF-8 session log writer (`nola-<epoch>-<log_id>.log` + `nola.log` hardlink) with optional
/// UE4SS dual-pipe mirror.
class AsyncLogSink
{
  public:
    static constexpr size_t kSoftCap = 8192;
    static constexpr size_t kWarnHardCap = 16384;
    static constexpr size_t kMaxTrustedSecrets = 512;
    static constexpr size_t kMaxLanSecrets = 64;
    static constexpr size_t kMaxPendingReports = 8;
    static constexpr int kKeepReports = 20;

    struct Item
    {
        nola::LogLevel lvl = nola::LogLevel::Info;
        SYSTEMTIME ts{};
        std::string line;
        bool force_ue4ss = false;
    };

    /// One support-report request. The fixed path is minted at request time; the worker writes it once the lines
    /// queued before the request are on disk, then again when `due` passes.
    struct ReportJob
    {
        std::string header;
        std::wstring path;
        uint64_t need = 0; // lines pushed before the request; the first file waits until all are written
        std::chrono::steady_clock::time_point due{};
        bool firstDone = false; // first file handed to the worker
        bool saved = false;     // some write of this request succeeded
        unsigned attempts = 0;
    };

    struct ReportRun
    {
        ReportJob job;
        bool last = false;
    };

    ~AsyncLogSink()
    {
        stop_and_flush("dtor");
    }

    void set_callbacks(SinkCallbacks cbs)
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        cbs_ = std::move(cbs);
    }

    void set_scrub_enabled(bool on)
    {
        scrubOn_.store(on, std::memory_order_relaxed);
    }

    bool scrub_enabled() const
    {
        return scrubOn_.load(std::memory_order_relaxed);
    }

    /// Register a runtime PII secret (OS username/hostname, Steam/EOS persona, configured peer). Lock-light; never
    /// blocks on sendMu_. Trusted names fill their own tier (a full tier drops newcomers); LAN names skip generic
    /// stop-words and evict the oldest LAN name once their small tier is full.
    void add_secret(std::string_view raw, SecretTier tier = SecretTier::Trusted)
    {
        std::string norm = SecretTable::normalize_secret(raw);
        if (norm.empty())
            return;
        if (tier == SecretTier::Lan && SecretTable::is_stop_word(norm))
            return;
        std::lock_guard<std::mutex> lk(secretMu_);
        for (const auto &cur : trustedSecrets_)
        {
            if (cur == norm)
                return;
        }
        const auto lanIt = std::find(lanSecrets_.begin(), lanSecrets_.end(), norm);
        if (tier == SecretTier::Lan)
        {
            if (lanIt != lanSecrets_.end())
                return;
            if (lanSecrets_.size() >= kMaxLanSecrets)
                lanSecrets_.erase(lanSecrets_.begin());
            lanSecrets_.push_back(std::move(norm));
        }
        else
        {
            if (trustedSecrets_.size() >= kMaxTrustedSecrets)
                return;
            if (lanIt != lanSecrets_.end())
                lanSecrets_.erase(lanIt);
            trustedSecrets_.push_back(std::move(norm));
        }
        secretGen_.fetch_add(1, std::memory_order_release);
    }

    /// Register the bare host name of a configured peer address (`name`, `name:port`, `[name]:port`). IP literals
    /// and loopback are skipped.
    void add_peer_secret(std::string_view addr)
    {
        const std::string host = SecretTable::peer_host_name(addr);
        if (!host.empty())
            add_secret(host, SecretTier::Trusted);
    }

    /// Schedule a scrubbed support report. The first file is written as soon as every line queued before this call
    /// has been written (so the request marker is in it); the same file is rewritten `after_s` seconds later with
    /// whatever was logged in between. A request that arrives while an earlier one has not produced its first file
    /// yet replaces that request; at most kMaxPendingReports reports wait for their rewrite.
    /// Lock order invariant: takes ONLY `qMu_` (never `sendMu_`, never the filesystem), so the game thread cannot
    /// stall behind a multi-MB write.
    bool request_report(const std::string &header, double after_s = 20.0)
    {
        if (after_s < 0.0)
            after_s = 0.0;
        if (after_s > 120.0)
            after_s = 120.0;
        const auto delay =
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(after_s));
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (!running_ || stop_ || reportDir_.empty())
                return false;
            const auto due = std::chrono::steady_clock::now() + delay;
            if (!reports_.empty() && (!reports_.back().firstDone || reports_.size() >= kMaxPendingReports))
            {
                ReportJob &j = reports_.back();
                j.header = header;
                j.due = due;
                if (!j.firstDone)
                    j.need = pushed_;
            }
            else
            {
                const uint64_t epoch = static_cast<uint64_t>(std::time(nullptr));
                if (epoch == reportEpoch_)
                    ++reportSeq_;
                else
                {
                    reportEpoch_ = epoch;
                    reportSeq_ = 0;
                }
                std::wstring name = L"nola_report_" + std::to_wstring(epoch);
                if (reportSeq_ > 0)
                    name += L"_" + std::to_wstring(reportSeq_);
                name += L".txt";
                ReportJob j;
                j.header = header;
                j.path = reportDir_ + name;
                j.need = pushed_;
                j.due = due;
                reports_.push_back(std::move(j));
            }
        }
        cv_.notify_one();
        return true;
    }

    std::wstring last_report_wpath() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return lastReportPath_;
    }

    /// Report requests that have not been finalized yet.
    size_t pending_reports() const
    {
        std::lock_guard<std::mutex> qlk(qMu_);
        return reports_.size();
    }

    /// Initialize file target (honoring `NOLA_LOG_DIR` & `NOLA_LOG_ACTIVE_PATH` hot-reload env vars) and start worker
    /// thread.
    bool start(const LogConfig &cfg = {})
    {
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (running_)
                return true;
        }
        std::wstring dir;
        {
            std::lock_guard<std::mutex> slk(sendMu_);
            if (!init_target_locked(cfg))
                return false;
            dir = detail::parent_dir_w(activePath_);
        }
        std::lock_guard<std::mutex> qlk(qMu_);
        if (running_)
            return true;
        reportDir_ = std::move(dir);
        stop_ = false;
        running_ = true;
        th_ = std::thread([this] { worker(); });
        return true;
    }

    /// Enqueue a log line; captures enqueue-time wall clock and bypasses queue on Error or async==0.
    void enqueue(nola::LogLevel lvl, const std::string &line, bool force_ue4ss = false)
    {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const bool asyncOn = !cbs_.async_enabled || cbs_.async_enabled();
        if (lvl == nola::LogLevel::Error || !asyncOn)
        {
            std::lock_guard<std::mutex> slk(sendMu_);
            flush_locked(lvl == nola::LogLevel::Error ? "error" : "sync");
            Item one{lvl, st, line, force_ue4ss};
            write_batch_locked(&one, 1);
            return;
        }
        bool notify = false;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (running_ && !stop_)
            {
                const size_t cur = q_.size();
                if (cur >= kSoftCap && (lvl != nola::LogLevel::Warn || cur >= kWarnHardCap))
                {
                    ++pendingDrop_;
                    if (cbs_.on_drop)
                        cbs_.on_drop();
                    return;
                }
                q_.push_back({lvl, st, line, force_ue4ss});
                ++pushed_;
                const uint32_t sz = static_cast<uint32_t>(q_.size());
                if (sz > hwm_)
                    hwm_ = sz;
                if (cbs_.on_q_depth)
                    cbs_.on_q_depth(sz);
                notify = true;
            }
        }
        if (notify)
        {
            cv_.notify_one();
            return;
        }
        std::lock_guard<std::mutex> slk(sendMu_);
        flush_locked("sync");
        Item one{lvl, st, line, force_ue4ss};
        write_batch_locked(&one, 1);
    }

    void flush(const char *reason)
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        flush_locked(reason);
    }

    bool try_flush(const char *reason)
    {
        std::unique_lock<std::mutex> slk(sendMu_, std::try_to_lock);
        if (!slk.owns_lock())
            return false;
        flush_locked(reason);
        return true;
    }

    /// Drain queue, flush to disk, join worker thread, and close file handle (future post-shutdown writes reopen
    /// append-only).
    void stop_and_flush(const char *reason)
    {
        std::thread joinTh;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (running_)
            {
                stop_ = true;
                running_ = false;
                joinTh = std::move(th_);
            }
        }
        cv_.notify_all();
        if (joinTh.joinable())
            joinTh.join();
        std::lock_guard<std::mutex> slk(sendMu_);
        flush_locked(reason);
        std::vector<ReportJob> jobs;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            jobs.swap(reports_);
        }
        // Shutdown and hot reload wait on this: only the newest request gets its final file. Older ones already
        // wrote their first file, which holds everything up to their own key press.
        if (!jobs.empty())
            write_report_locked(jobs.back(), true, true);
        if (hFile_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hFile_);
            hFile_ = INVALID_HANDLE_VALUE;
        }
    }

    std::wstring active_wpath() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return activePath_;
    }

    std::string active_path() const
    {
        return nola::utf::w2u(active_wpath());
    }

    std::wstring link_wpath() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return linkPath_;
    }

    std::string session_id() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return sessionId_;
    }

    bool reattached() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return reattached_;
    }

    bool used_fallback() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return usedFallback_;
    }

    bool hardlink_ok() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return hardlinkOk_;
    }

    int64_t keep_limit() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return keep_;
    }

  private:
    bool init_target_locked(const LogConfig &cfg)
    {
        if (hFile_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hFile_);
            hFile_ = INVALID_HANDLE_VALUE;
        }
        reattached_ = false;
        usedFallback_ = false;
        hardlinkOk_ = false;
        keep_ = cfg.keep;
        linkPath_.clear();

        if (cfg.respect_env_override)
        {
            std::wstring activeEnv = detail::get_env_w(L"NOLA_LOG_ACTIVE_PATH");
            if (!activeEnv.empty())
            {
                DWORD err = ERROR_SUCCESS;
                HANDLE h = detail::open_append_handle(activeEnv, &err);
                if (h != INVALID_HANDLE_VALUE)
                {
                    hFile_ = h;
                    activePath_ = activeEnv;
                    std::wstring idEnv = detail::get_env_w(L"NOLA_LOG_ID");
                    sessionId_ = idEnv.empty() ? (!cfg.session_id.empty() ? cfg.session_id : detail::make_hex_id())
                                               : nola::utf::w2u(idEnv);
                    std::wstring candidateLink = detail::parent_dir_w(activeEnv) + L"nola.log";
                    DWORD attr = GetFileAttributesW(candidateLink.c_str());
                    if (attr != INVALID_FILE_ATTRIBUTES)
                    {
                        linkPath_ = candidateLink;
                        hardlinkOk_ = true;
                    }
                    reattached_ = true;
                    return true;
                }
            }
        }

        std::wstring dir;
        if (cfg.respect_env_override)
            dir = detail::get_env_w(L"NOLA_LOG_DIR");
        if (dir.empty())
            dir = cfg.primary_dir;
        if (dir.empty())
        {
            std::wstring ue = detail::module_dir_w(GetModuleHandleW(L"UE4SS.dll"));
            if (!ue.empty())
                dir = ue + L"logs\\";
        }
        if (dir.empty())
        {
            std::wstring exe = detail::module_dir_w(nullptr);
            if (!exe.empty())
                dir = exe + L"ue4ss\\logs\\";
        }
        if (dir.empty())
            dir = cfg.fallback_dir;
        dir = detail::ensure_trailing_sep(dir);
        detail::create_dir_tree(dir);

        sessionId_ = cfg.session_id.empty() ? detail::make_hex_id() : cfg.session_id;
        const uint64_t epoch = static_cast<uint64_t>(std::time(nullptr));
        const std::wstring baseName = L"nola-" + std::to_wstring(epoch) + L"-" + nola::utf::u2w(sessionId_) + L".log";

        DWORD err = ERROR_SUCCESS;
        std::wstring chosenDir = dir;
        std::wstring candidatePath = chosenDir + baseName;
        HANDLE h = detail::open_append_handle(candidatePath, &err);
        if (h == INVALID_HANDLE_VALUE && !cfg.fallback_dir.empty())
        {
            std::wstring fb = detail::ensure_trailing_sep(cfg.fallback_dir);
            if (!detail::equal_icase_w(fb, chosenDir))
            {
                detail::create_dir_tree(fb);
                chosenDir = fb;
                candidatePath = chosenDir + baseName;
                h = detail::open_append_handle(candidatePath, &err);
                if (h != INVALID_HANDLE_VALUE)
                    usedFallback_ = true;
            }
        }
        if (h == INVALID_HANDLE_VALUE)
            return false;

        hFile_ = h;
        activePath_ = candidatePath;

        detail::prune_old_logs(chosenDir, cfg.keep, activePath_);

        std::wstring lnk = chosenDir + L"nola.log";
        DeleteFileW(lnk.c_str());
        if (CreateHardLinkW(lnk.c_str(), activePath_.c_str(), nullptr))
        {
            linkPath_ = lnk;
            hardlinkOk_ = true;
        }

        SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", activePath_.c_str());
        SetEnvironmentVariableW(L"NOLA_LOG_ID", nola::utf::u2w(sessionId_).c_str());
        return true;
    }

    void sync_secrets_locked()
    {
        const uint64_t gen = secretGen_.load(std::memory_order_acquire);
        if (gen == localSecretGen_)
            return;
        std::vector<std::string> snap;
        {
            std::lock_guard<std::mutex> lk(secretMu_);
            snap.reserve(trustedSecrets_.size() + lanSecrets_.size());
            snap.insert(snap.end(), trustedSecrets_.begin(), trustedSecrets_.end());
            snap.insert(snap.end(), lanSecrets_.begin(), lanSecrets_.end());
        }
        localSecrets_.rebuild(snap);
        localSecretGen_ = gen;
    }

    void write_report_locked(ReportJob &job, bool last, bool shutdown = false)
    {
        const bool first = job.attempts++ == 0;
        auto finish = [&](bool ok) {
            ReportEvent ev;
            ev.path = job.path;
            ev.ok = ok;
            ev.first = first;
            ev.last = last;
            ev.newly_saved = ok && !job.saved;
            ev.shutdown = shutdown;
            if (ok)
                job.saved = true;
            if (!ok)
            {
                const std::string msg = std::string("log.report_failed first=") + (first ? "1" : "0") +
                                        " last=" + (last ? "1" : "0") + " saved=" + (job.saved ? "1" : "0");
                emit_direct_meta_locked(nola::LogLevel::Warn, msg.c_str(), true);
            }
            if (cbs_.on_report)
                cbs_.on_report(ev);
        };
        if (activePath_.empty() || job.path.empty())
        {
            finish(false);
            return;
        }
        const std::string &header = job.header;
        if (hFile_ != INVALID_HANDLE_VALUE)
            FlushFileBuffers(hFile_);

        // Open a separate GENERIC_READ handle because hFile_ is FILE_APPEND_DATA-only.
        HANDLE hr =
            CreateFileW(activePath_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        std::string logBody;
        if (hr != INVALID_HANDLE_VALUE)
        {
            LARGE_INTEGER fsz{};
            constexpr uint64_t kHeadMax = 64 * 1024;
            constexpr uint64_t kTailMax = 4 * 1024 * 1024;
            auto read_exact = [](HANDLE h, size_t maxBytes) -> std::string {
                std::string buf(maxBytes, '\0');
                size_t got = 0;
                while (got < maxBytes)
                {
                    DWORD r = 0;
                    if (!ReadFile(h, buf.data() + got, static_cast<DWORD>(maxBytes - got), &r, nullptr) || r == 0)
                        break;
                    got += r;
                }
                buf.resize(got);
                return buf;
            };
            if (GetFileSizeEx(hr, &fsz) && fsz.QuadPart > 0)
            {
                const uint64_t total = static_cast<uint64_t>(fsz.QuadPart);
                if (total <= kHeadMax + kTailMax)
                {
                    logBody = read_exact(hr, static_cast<size_t>(total));
                }
                else
                {
                    std::string head = read_exact(hr, static_cast<size_t>(kHeadMax));
                    const size_t lastNl = head.rfind('\n');
                    if (lastNl != std::string::npos)
                        head.resize(lastNl + 1);
                    LARGE_INTEGER off{};
                    off.QuadPart = static_cast<LONGLONG>(total - kTailMax);
                    std::string tail;
                    if (SetFilePointerEx(hr, off, nullptr, FILE_BEGIN))
                    {
                        tail = read_exact(hr, static_cast<size_t>(kTailMax));
                        const size_t firstNl = tail.find('\n');
                        if (firstNl != std::string::npos)
                            tail.erase(0, firstNl + 1);
                    }
                    logBody = std::move(head);
                    logBody.append("\n--- [truncated middle] ---\n");
                    logBody.append(tail);
                }
            }
            CloseHandle(hr);
        }

        const bool scrub = scrubOn_.load(std::memory_order_relaxed);
        if (scrub)
            sync_secrets_locked();

        auto append_scrubbed_block = [&](std::string_view block, std::string &dst) {
            size_t pos = 0;
            while (pos < block.size())
            {
                size_t nl = block.find('\n', pos);
                const bool hasNl = (nl != std::string_view::npos);
                if (!hasNl)
                    nl = block.size();
                std::string_view ln = block.substr(pos, nl - pos);
                const bool hasCr = (!ln.empty() && ln.back() == '\r');
                if (hasCr)
                    ln.remove_suffix(1);
                if (scrub)
                    dst.append(scrub_line(ln, localSecrets_));
                else
                    dst.append(ln);
                if (hasNl)
                    dst.push_back('\n');
                pos = hasNl ? (nl + 1) : block.size();
            }
        };

        std::string report;
        report.reserve(header.size() + logBody.size() + 128);
        if (!header.empty())
        {
            append_scrubbed_block(header, report);
            if (report.empty() || report.back() != '\n')
                report.push_back('\n');
        }
        append_scrubbed_block(logBody, report);

        const std::wstring &dst = job.path;
        if (nola::fs::write_atomic(dst, report))
        {
            lastReportPath_ = dst;
            detail::prune_old_reports(detail::parent_dir_w(dst), kKeepReports, dst);
            const std::string rawDst = nola::utf::w2u(dst);
            std::string escDst;
            escDst.reserve(rawDst.size() + 8);
            for (char ch : rawDst)
            {
                if (ch == '\\' || ch == '"')
                    escDst.push_back('\\');
                escDst.push_back(ch);
            }
            const std::string msg = "log.report_saved path=\"" + escDst + "\" bytes=" + std::to_string(report.size()) +
                                    " first=" + (first ? "1" : "0") + " last=" + (last ? "1" : "0");
            emit_direct_meta_locked(nola::LogLevel::Info, msg.c_str(), true);
            finish(true);
        }
        else
        {
            finish(false);
        }
    }

    /// True when some request needs the worker: its first file (the caller has already seen an empty queue) or its
    /// delayed rewrite is due. Caller holds qMu_.
    bool report_ready_locked(std::chrono::steady_clock::time_point now) const
    {
        for (const auto &j : reports_)
        {
            if (!j.firstDone || now >= j.due)
                return true;
        }
        return false;
    }

    void write_batch_locked(const Item *items, size_t n)
    {
        if (!items || n == 0)
            return;
        const auto t0 = std::chrono::steady_clock::now();
        const bool scrub = scrubOn_.load(std::memory_order_relaxed);
        if (scrub)
            sync_secrets_locked();

        std::vector<std::string> scrubbed;
        if (scrub)
        {
            scrubbed.reserve(n);
            for (size_t i = 0; i < n; ++i)
                scrubbed.push_back(scrub_line(items[i].line, localSecrets_));
        }

        if (!activePath_.empty())
        {
            std::string buf;
            buf.reserve(n * 128);
            for (size_t i = 0; i < n; ++i)
            {
                detail::format_ts(items[i].ts, buf);
                buf.append(scrub ? scrubbed[i] : items[i].line);
                buf.push_back('\n');
            }
            HANDLE h = hFile_;
            bool closeTemp = false;
            if (h == INVALID_HANDLE_VALUE)
            {
                h = detail::open_append_handle(activePath_);
                closeTemp = (h != INVALID_HANDLE_VALUE);
            }
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD written = 0;
                WriteFile(h, buf.data(), static_cast<DWORD>(buf.size()), &written, nullptr);
                if (closeTemp)
                    CloseHandle(h);
            }
        }

        if (cbs_.ue4ss_out)
        {
            const bool allToUe4ss = cbs_.ue4ss_all_enabled && cbs_.ue4ss_all_enabled();
            for (size_t i = 0; i < n; ++i)
            {
                if (items[i].force_ue4ss || allToUe4ss || items[i].lvl >= nola::LogLevel::Warn)
                    cbs_.ue4ss_out(items[i].lvl, scrub ? scrubbed[i] : items[i].line);
            }
        }

        const uint64_t us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
        if (cbs_.on_sent)
            cbs_.on_sent(static_cast<uint64_t>(n), us);
    }

    void emit_direct_meta_locked(nola::LogLevel lvl, const char *body, bool forceUe4ss = false)
    {
        const char *pfx = (lvl == nola::LogLevel::Warn) ? "[WARN] " : (lvl == nola::LogLevel::Info ? "" : "[DBG] ");
        std::string r = cbs_.role_fn ? cbs_.role_fn() : "none";
        SYSTEMTIME st{};
        GetLocalTime(&st);
        Item one{lvl, st, "[NOLA:" + r + "] " + pfx + body, forceUe4ss};
        write_batch_locked(&one, 1);
    }

    void flush_locked(const char *reason)
    {
        std::vector<Item> batch;
        uint64_t droppedNow = 0;
        uint32_t hwmSnap = 0;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (!q_.empty())
            {
                batch.reserve(q_.size());
                while (!q_.empty())
                {
                    batch.push_back(std::move(q_.front()));
                    q_.pop_front();
                }
                popped_ += batch.size();
                if (cbs_.on_q_depth)
                    cbs_.on_q_depth(0);
            }
            if (pendingDrop_ > 0)
            {
                droppedNow = pendingDrop_;
                pendingDrop_ = 0;
                hwmSnap = hwm_;
            }
        }
        const auto t0 = std::chrono::steady_clock::now();
        write_batch_locked(batch.data(), batch.size());
        if (droppedNow > 0)
        {
            char db[160];
            std::snprintf(db, sizeof db, "log.async_drop dropped=%llu hwm=%u cap=%zu kept_warn_err=1",
                          (unsigned long long)droppedNow, (unsigned)hwmSnap, kSoftCap);
            emit_direct_meta_locked(nola::LogLevel::Warn, db);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!batch.empty() && ms > 50.0)
        {
            char fb[160];
            std::snprintf(fb, sizeof fb, "log.async_flush why=%s drained=%zu ms=%.1f", reason ? reason : "flush",
                          batch.size(), ms);
            emit_direct_meta_locked(nola::LogLevel::Warn, fb);
        }
    }

    void worker()
    {
        std::vector<Item> batch;
        batch.reserve(256);
        std::vector<ReportRun> runs;
        for (;;)
        {
            {
                std::unique_lock<std::mutex> qlk(qMu_);
                for (;;)
                {
                    const auto now = std::chrono::steady_clock::now();
                    if (!q_.empty() || stop_ || report_ready_locked(now))
                        break;
                    if (reports_.empty())
                    {
                        cv_.wait(qlk);
                        continue;
                    }
                    auto wake = reports_.front().due;
                    for (const auto &j : reports_)
                        wake = std::min(wake, j.due);
                    cv_.wait_until(qlk, wake);
                }
                if (q_.empty() && stop_)
                    break;
            }
            std::lock_guard<std::mutex> slk(sendMu_);
            batch.clear();
            runs.clear();
            uint64_t droppedNow = 0;
            uint32_t hwmSnap = 0;
            {
                std::lock_guard<std::mutex> qlk(qMu_);
                const size_t n = std::min<size_t>(q_.size(), 256);
                for (size_t i = 0; i < n; ++i)
                {
                    batch.push_back(std::move(q_.front()));
                    q_.pop_front();
                }
                popped_ += n;
                if (cbs_.on_q_depth)
                    cbs_.on_q_depth(static_cast<uint32_t>(q_.size()));
                if (pendingDrop_ > 0 && q_.size() < kSoftCap / 2)
                {
                    droppedNow = pendingDrop_;
                    pendingDrop_ = 0;
                    hwmSnap = hwm_;
                }
            }
            write_batch_locked(batch.data(), batch.size());
            if (droppedNow > 0)
            {
                char db[160];
                std::snprintf(db, sizeof db, "log.async_drop dropped=%llu hwm=%u cap=%zu kept_warn_err=1",
                              (unsigned long long)droppedNow, (unsigned)hwmSnap, kSoftCap);
                emit_direct_meta_locked(nola::LogLevel::Warn, db);
            }
            // Every line queued before a request is on disk once popped_ reaches its mark (pops and the writes that
            // follow them share one sendMu_ hold), so a request never waits for the queue to run dry.
            {
                std::lock_guard<std::mutex> qlk(qMu_);
                const auto now = std::chrono::steady_clock::now();
                for (auto it = reports_.begin(); it != reports_.end();)
                {
                    if (now >= it->due)
                    {
                        runs.push_back({std::move(*it), true});
                        it = reports_.erase(it);
                    }
                    else if (!it->firstDone && popped_ >= it->need)
                    {
                        it->firstDone = true;
                        runs.push_back({*it, false});
                        ++it;
                    }
                    else
                    {
                        ++it;
                    }
                }
            }
            for (auto &r : runs)
            {
                write_report_locked(r.job, r.last);
                if (!r.last)
                    carry_report_progress(r.job);
            }
        }
    }

    /// A first file was written while the request keeps waiting for its rewrite: hand the attempt count and saved
    /// flag back to the pending entry. Caller holds sendMu_.
    void carry_report_progress(const ReportJob &done)
    {
        std::lock_guard<std::mutex> qlk(qMu_);
        for (auto &j : reports_)
        {
            if (j.path == done.path)
            {
                j.attempts = done.attempts;
                j.saved = done.saved;
                return;
            }
        }
    }

    mutable std::mutex sendMu_;
    mutable std::mutex qMu_;
    std::condition_variable cv_;
    std::deque<Item> q_;
    bool stop_ = false;
    bool running_ = false;
    std::vector<ReportJob> reports_;
    std::wstring reportDir_;
    uint64_t pushed_ = 0;
    uint64_t popped_ = 0;
    uint64_t reportEpoch_ = 0;
    unsigned reportSeq_ = 0;
    uint64_t pendingDrop_ = 0;
    uint32_t hwm_ = 0;
    std::thread th_;

    std::atomic<bool> scrubOn_{true};
    std::mutex secretMu_;
    std::vector<std::string> trustedSecrets_;
    std::vector<std::string> lanSecrets_;
    std::atomic<uint64_t> secretGen_{0};
    uint64_t localSecretGen_ = 0;
    SecretTable localSecrets_;

    HANDLE hFile_ = INVALID_HANDLE_VALUE;
    std::wstring activePath_;
    std::wstring linkPath_;
    std::wstring lastReportPath_;
    std::string sessionId_;
    bool reattached_ = false;
    bool usedFallback_ = false;
    bool hardlinkOk_ = false;
    int64_t keep_ = 20;
    SinkCallbacks cbs_;
};

} // namespace nola::log
