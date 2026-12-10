#pragma once
// Zero-dependency RFC 1950 (zlib) and RFC 1951 (deflate) decompressor shared by s2r_net and Pak V3-V11 readers.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace nola::zlib
{
inline uint32_t adler32(std::string_view data, uint32_t a = 1)
{
    uint32_t s1 = a & 0xFFFFu, s2 = (a >> 16) & 0xFFFFu;
    size_t i = 0, n = data.size();
    while (i < n)
    {
        const size_t blk = std::min<size_t>(n - i, 5552);
        for (size_t k = 0; k < blk; ++k)
        {
            s1 += static_cast<unsigned char>(data[i + k]);
            s2 += s1;
        }
        s1 %= 65521u;
        s2 %= 65521u;
        i += blk;
    }
    return (s2 << 16) | s1;
}

namespace detail
{
inline constexpr uint16_t kLBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
inline constexpr uint8_t kLExt[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
inline constexpr uint16_t kDBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                        33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
inline constexpr uint8_t kDExt[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
inline constexpr uint8_t kCLOrd[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

struct BitR
{
    const uint8_t *p;
    size_t n;
    size_t pos = 0;
    uint64_t acc = 0;
    int cnt = 0;
    bool err = false;

    uint32_t bits(int need)
    {
        while (cnt < need)
        {
            if (pos >= n)
            {
                err = true;
                return 0;
            }
            acc |= static_cast<uint64_t>(p[pos++]) << cnt;
            cnt += 8;
        }
        const uint32_t v = static_cast<uint32_t>(acc & ((1ull << need) - 1));
        acc >>= need;
        cnt -= need;
        return v;
    }

    void align()
    {
        acc = 0;
        cnt = 0;
    }
};

struct Huff
{
    uint16_t count[16];
    uint16_t sym[320];
};

enum class Kind : uint8_t
{
    codes,
    lens,
    dists,
    fixed
};

inline bool huff_build(Huff &h, const uint8_t *len, int n, Kind k)
{
    std::memset(h.count, 0, sizeof(h.count));
    for (int i = 0; i < n; ++i)
        h.count[len[i]]++;
    if (h.count[0] == n)
        return k == Kind::dists || k == Kind::fixed;
    int left = 1, maxl = 0;
    for (int b = 1; b < 16; ++b)
    {
        left <<= 1;
        left -= h.count[b];
        if (left < 0)
            return false;
        if (h.count[b])
            maxl = b;
    }
    if (left > 0 && k != Kind::fixed && (k == Kind::codes || maxl != 1))
        return false;
    uint16_t offs[16];
    offs[1] = 0;
    for (int b = 1; b < 15; ++b)
        offs[b + 1] = static_cast<uint16_t>(offs[b] + h.count[b]);
    for (int i = 0; i < n; ++i)
        if (len[i])
            h.sym[offs[len[i]]++] = static_cast<uint16_t>(i);
    return true;
}

inline int huff_decode(BitR &br, const Huff &h)
{
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; ++l)
    {
        code |= static_cast<int>(br.bits(1));
        if (br.err)
            return -1;
        const int count = h.count[l];
        if (code - count < first)
            return h.sym[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

inline bool inflate_codes(BitR &br, std::string &out, const Huff &lc, const Huff &dc, std::string *err, size_t max_out)
{
    while (true)
    {
        int s = huff_decode(br, lc);
        if (s < 0)
        {
            if (err)
                *err = "invalid code";
            return false;
        }
        if (s < 256)
        {
            if (out.size() + 1 > max_out)
            {
                if (err)
                    *err = "output too large";
                return false;
            }
            out.push_back(static_cast<char>(s));
            continue;
        }
        if (s == 256)
            return true;
        s -= 257;
        if (s >= 29)
        {
            if (err)
                *err = "invalid literal/length code";
            return false;
        }
        const size_t len_val = kLBase[s] + br.bits(kLExt[s]);
        const int ds = huff_decode(br, dc);
        if (ds < 0 || ds >= 30)
        {
            if (err)
                *err = "invalid distance code";
            return false;
        }
        const size_t dist = kDBase[ds] + br.bits(kDExt[ds]);
        if (br.err)
        {
            if (err)
                *err = "incomplete or truncated stream";
            return false;
        }
        if (dist > out.size())
        {
            if (err)
                *err = "invalid distance too far back";
            return false;
        }
        if (out.size() + len_val > max_out)
        {
            if (err)
                *err = "output too large";
            return false;
        }
        const size_t from = out.size() - dist;
        for (size_t k = 0; k < len_val; ++k)
            out.push_back(out[from + k]);
    }
}

inline bool inflate_blocks(BitR &br, std::string &out, std::string *err, size_t max_out)
{
    bool final = false;
    while (!final)
    {
        final = br.bits(1) != 0;
        const uint32_t type = br.bits(2);
        if (br.err)
        {
            if (err)
                *err = "incomplete or truncated stream";
            return false;
        }
        if (type == 0)
        {
            br.align();
            if (br.pos + 4 > br.n)
            {
                if (err)
                    *err = "incomplete or truncated stream";
                return false;
            }
            const uint32_t len = br.p[br.pos] | (br.p[br.pos + 1] << 8);
            const uint32_t nlen = br.p[br.pos + 2] | (br.p[br.pos + 3] << 8);
            br.pos += 4;
            if ((len ^ 0xFFFFu) != nlen)
            {
                if (err)
                    *err = "invalid stored block lengths";
                return false;
            }
            if (br.pos + len > br.n)
            {
                if (err)
                    *err = "incomplete or truncated stream";
                return false;
            }
            if (out.size() + len > max_out)
            {
                if (err)
                    *err = "output too large";
                return false;
            }
            out.append(reinterpret_cast<const char *>(br.p + br.pos), len);
            br.pos += len;
        }
        else if (type == 1)
        {
            static const struct FixedTables
            {
                Huff fl{};
                Huff fd{};
                FixedTables()
                {
                    uint8_t l[288], dl[30];
                    for (int i = 0; i < 288; ++i)
                        l[i] = static_cast<uint8_t>(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
                    for (int i = 0; i < 30; ++i)
                        dl[i] = 5;
                    huff_build(fl, l, 288, Kind::fixed);
                    huff_build(fd, dl, 30, Kind::fixed);
                }
            } kFixed;
            if (!inflate_codes(br, out, kFixed.fl, kFixed.fd, err, max_out))
                return false;
        }
        else if (type == 2)
        {
            const int hlit = static_cast<int>(br.bits(5)) + 257;
            const int hdist = static_cast<int>(br.bits(5)) + 1;
            const int hclen = static_cast<int>(br.bits(4)) + 4;
            if (br.err || hlit > 286 || hdist > 30)
            {
                if (err)
                    *err = "too many length or distance symbols";
                return false;
            }
            uint8_t cl[19] = {0};
            for (int i = 0; i < hclen; ++i)
                cl[kCLOrd[i]] = static_cast<uint8_t>(br.bits(3));
            Huff ch;
            if (!huff_build(ch, cl, 19, Kind::codes))
            {
                if (err)
                    *err = "invalid code lengths set";
                return false;
            }
            uint8_t lens[316] = {0};
            int idx = 0;
            while (idx < hlit + hdist)
            {
                const int s = huff_decode(br, ch);
                if (s < 0)
                {
                    if (err)
                        *err = "invalid code lengths set";
                    return false;
                }
                if (s < 16)
                {
                    lens[idx++] = static_cast<uint8_t>(s);
                    continue;
                }
                uint8_t v = 0;
                int rep = 0;
                if (s == 16)
                {
                    if (!idx)
                    {
                        if (err)
                            *err = "invalid bit length repeat";
                        return false;
                    }
                    v = lens[idx - 1];
                    rep = 3 + static_cast<int>(br.bits(2));
                }
                else if (s == 17)
                {
                    rep = 3 + static_cast<int>(br.bits(3));
                }
                else
                {
                    rep = 11 + static_cast<int>(br.bits(7));
                }
                if (idx + rep > hlit + hdist)
                {
                    if (err)
                        *err = "invalid bit length repeat";
                    return false;
                }
                while (rep--)
                    lens[idx++] = v;
            }
            if (!lens[256])
            {
                if (err)
                    *err = "invalid code -- missing end-of-block";
                return false;
            }
            Huff lc, dc;
            if (!huff_build(lc, lens, hlit, Kind::lens))
            {
                if (err)
                    *err = "invalid literal/lengths set";
                return false;
            }
            if (!huff_build(dc, lens + hlit, hdist, Kind::dists))
            {
                if (err)
                    *err = "invalid distances set";
                return false;
            }
            if (!inflate_codes(br, out, lc, dc, err, max_out))
                return false;
        }
        else
        {
            if (err)
                *err = "invalid block type";
            return false;
        }
        if (br.err)
        {
            if (err)
                *err = "incomplete or truncated stream";
            return false;
        }
    }
    return true;
}
} // namespace detail

inline bool inflate_raw(std::string_view data, std::string &out, std::string *err = nullptr, size_t max_out = 64u << 20)
{
    out.clear();
    constexpr size_t kReserveCap = 64 * 1024;
    const size_t guess = std::min(max_out, data.size() > (kReserveCap - 256) / 8 ? kReserveCap : data.size() * 8 + 256);
    out.reserve(guess);
    detail::BitR br{reinterpret_cast<const uint8_t *>(data.data()), data.size()};
    return detail::inflate_blocks(br, out, err, max_out);
}

inline bool inflate_zlib(std::string_view data, std::string &out, std::string *err = nullptr,
                         size_t max_out = 64u << 20)
{
    out.clear();
    const uint8_t *p = reinterpret_cast<const uint8_t *>(data.data());
    if (data.size() < 2)
    {
        if (err)
            *err = "incomplete or truncated stream";
        return false;
    }
    if ((p[0] & 0x0F) != 8 || (p[0] >> 4) > 7 || ((p[0] << 8) | p[1]) % 31 != 0 || (p[1] & 0x20))
    {
        if (err)
            *err = "incorrect header check";
        return false;
    }
    constexpr size_t kReserveCap = 64 * 1024;
    const size_t guess = std::min(max_out, data.size() > (kReserveCap - 256) / 8 ? kReserveCap : data.size() * 8 + 256);
    out.reserve(guess);
    detail::BitR br{p + 2, data.size() - 2};
    if (!detail::inflate_blocks(br, out, err, max_out))
        return false;
    br.align();
    if (br.pos + 4 > br.n)
    {
        if (err)
            *err = "incomplete or truncated stream";
        return false;
    }
    const uint32_t want = (static_cast<uint32_t>(br.p[br.pos]) << 24) |
                          (static_cast<uint32_t>(br.p[br.pos + 1]) << 16) |
                          (static_cast<uint32_t>(br.p[br.pos + 2]) << 8) | static_cast<uint32_t>(br.p[br.pos + 3]);
    if (want != adler32(out))
    {
        if (err)
            *err = "incorrect data check";
        return false;
    }
    return true;
}

inline bool inflate_zlib(const void *src, size_t src_len, std::string &out, std::string *err = nullptr,
                         size_t max_out = 64u << 20)
{
    if (!src && src_len > 0)
    {
        if (err)
            *err = "null input";
        return false;
    }
    return inflate_zlib(std::string_view(reinterpret_cast<const char *>(src), src_len), out, err, max_out);
}

inline bool decompress_block(const void *src, size_t src_len, void *dst, size_t raw_len, std::string *err = nullptr)
{
    if (raw_len == 0)
        return true;
    if (!src || !dst || src_len == 0)
    {
        if (err)
            *err = "invalid block args";
        return false;
    }
    std::string out;
    if (!inflate_zlib(src, src_len, out, err, raw_len))
        return false;
    if (out.size() != raw_len)
    {
        if (err)
            *err = "unexpected decompressed size";
        return false;
    }
    std::memcpy(dst, out.data(), raw_len);
    return true;
}
} // namespace nola::zlib
