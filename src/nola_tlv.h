#pragma once
// Zero-dependency binary TLV framing and XXH64-verified NENV envelope.
#include "nola_hash.h"
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nola::tlv
{
inline constexpr uint8_t kMagic[4] = {'N', 'E', 'N', 'V'};
inline constexpr uint16_t kFormatVer = 1;
inline constexpr uint16_t kFlagCompressed = 1;
inline constexpr size_t kFrameHeaderBytes = 24;
inline constexpr size_t kRecordHeaderBytes = 6;

namespace detail
{
inline void append_u16(std::vector<uint8_t> &out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

inline void append_u32(std::vector<uint8_t> &out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

inline void append_u64(std::vector<uint8_t> &out, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

inline uint16_t read_u16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_u32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t read_u64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v |= static_cast<uint64_t>(p[i]) << (i * 8);
    return v;
}
} // namespace detail

class Writer
{
  public:
    void clear()
    {
        buf_.clear();
    }

    void reserve(size_t n)
    {
        buf_.reserve(n);
    }

    bool write_tag(uint16_t tag, const void *data, size_t len)
    {
        if (len > 0xFFFFFFFFu || (len > 0 && !data))
            return false;
        detail::append_u16(buf_, tag);
        detail::append_u32(buf_, static_cast<uint32_t>(len));
        if (len > 0)
        {
            const auto *p = static_cast<const uint8_t *>(data);
            buf_.insert(buf_.end(), p, p + len);
        }
        return true;
    }

    bool write_span(uint16_t tag, std::span<const uint8_t> s)
    {
        return write_tag(tag, s.data(), s.size());
    }

    bool write_str(uint16_t tag, std::string_view sv)
    {
        return write_tag(tag, sv.data(), sv.size());
    }

    void write_u8(uint16_t tag, uint8_t v)
    {
        detail::append_u16(buf_, tag);
        detail::append_u32(buf_, 1u);
        buf_.push_back(v);
    }

    void write_u16(uint16_t tag, uint16_t v)
    {
        detail::append_u16(buf_, tag);
        detail::append_u32(buf_, 2u);
        detail::append_u16(buf_, v);
    }

    void write_u32(uint16_t tag, uint32_t v)
    {
        detail::append_u16(buf_, tag);
        detail::append_u32(buf_, 4u);
        detail::append_u32(buf_, v);
    }

    void write_u64(uint16_t tag, uint64_t v)
    {
        detail::append_u16(buf_, tag);
        detail::append_u32(buf_, 8u);
        detail::append_u64(buf_, v);
    }

    void write_i32(uint16_t tag, int32_t v)
    {
        write_u32(tag, static_cast<uint32_t>(v));
    }

    void write_i64(uint16_t tag, int64_t v)
    {
        write_u64(tag, static_cast<uint64_t>(v));
    }

    void write_f32(uint16_t tag, float v)
    {
        write_u32(tag, std::bit_cast<uint32_t>(v));
    }

    void write_f64(uint16_t tag, double v)
    {
        write_u64(tag, std::bit_cast<uint64_t>(v));
    }

    const std::vector<uint8_t> &bytes() const
    {
        return buf_;
    }

    std::vector<uint8_t> take()
    {
        return std::move(buf_);
    }

  private:
    std::vector<uint8_t> buf_;
};

class Reader
{
  public:
    explicit Reader(std::span<const uint8_t> buf) : buf_(buf)
    {
    }

    Reader(const void *data, size_t len)
        : buf_(data && len ? std::span<const uint8_t>(static_cast<const uint8_t *>(data), len)
                           : std::span<const uint8_t>{})
    {
    }

    bool next(uint16_t &tag, std::span<const uint8_t> &payload)
    {
        if (corrupt_ || pos_ == buf_.size())
            return false;
        const size_t rem = buf_.size() - pos_;
        if (rem < kRecordHeaderBytes)
        {
            corrupt_ = true;
            return false;
        }
        const uint8_t *p = buf_.data() + pos_;
        tag = detail::read_u16(p);
        const uint32_t len = detail::read_u32(p + 2);
        if (static_cast<size_t>(len) > rem - kRecordHeaderBytes)
        {
            corrupt_ = true;
            return false;
        }
        payload = buf_.subspan(pos_ + kRecordHeaderBytes, len);
        pos_ += kRecordHeaderBytes + static_cast<size_t>(len);
        return true;
    }

    bool corrupt() const
    {
        return corrupt_;
    }

    bool eof() const
    {
        return !corrupt_ && pos_ == buf_.size();
    }

    static std::string_view as_str(std::span<const uint8_t> p)
    {
        return p.empty() ? std::string_view{} : std::string_view(reinterpret_cast<const char *>(p.data()), p.size());
    }

    static bool as_u8(std::span<const uint8_t> p, uint8_t &out)
    {
        if (p.size() != 1)
            return false;
        out = p[0];
        return true;
    }

    static bool as_u16(std::span<const uint8_t> p, uint16_t &out)
    {
        if (p.size() != 2)
            return false;
        out = detail::read_u16(p.data());
        return true;
    }

    static bool as_u32(std::span<const uint8_t> p, uint32_t &out)
    {
        if (p.size() != 4)
            return false;
        out = detail::read_u32(p.data());
        return true;
    }

    static bool as_u64(std::span<const uint8_t> p, uint64_t &out)
    {
        if (p.size() != 8)
            return false;
        out = detail::read_u64(p.data());
        return true;
    }

    static bool as_i32(std::span<const uint8_t> p, int32_t &out)
    {
        uint32_t u = 0;
        if (!as_u32(p, u))
            return false;
        out = static_cast<int32_t>(u);
        return true;
    }

    static bool as_i64(std::span<const uint8_t> p, int64_t &out)
    {
        uint64_t u = 0;
        if (!as_u64(p, u))
            return false;
        out = static_cast<int64_t>(u);
        return true;
    }

    static bool as_f32(std::span<const uint8_t> p, float &out)
    {
        uint32_t u = 0;
        if (!as_u32(p, u))
            return false;
        out = std::bit_cast<float>(u);
        return true;
    }

    static bool as_f64(std::span<const uint8_t> p, double &out)
    {
        uint64_t u = 0;
        if (!as_u64(p, u))
            return false;
        out = std::bit_cast<double>(u);
        return true;
    }

  private:
    std::span<const uint8_t> buf_;
    size_t pos_ = 0;
    bool corrupt_ = false;
};

inline std::vector<uint8_t> pack_frame(std::span<const uint8_t> body, uint16_t flags = 0)
{
    std::vector<uint8_t> out;
    out.reserve(kFrameHeaderBytes + body.size());
    out.insert(out.end(), kMagic, kMagic + 4);
    detail::append_u16(out, kFormatVer);
    detail::append_u16(out, flags);
    detail::append_u64(out, static_cast<uint64_t>(body.size()));
    detail::append_u64(out, ::nola::hash::xxh64(body.data(), body.size(), 0));
    if (!body.empty())
        out.insert(out.end(), body.begin(), body.end());
    return out;
}

inline bool unpack_frame(std::span<const uint8_t> frame, std::span<const uint8_t> &body_out,
                         uint16_t *flags_out = nullptr, std::string *err_out = nullptr)
{
    auto fail = [&](const char *why) {
        if (err_out)
            *err_out = why;
        body_out = {};
        return false;
    };
    if (frame.size() < kFrameHeaderBytes)
        return fail("truncated_header");
    if (std::memcmp(frame.data(), kMagic, 4) != 0)
        return fail("bad_magic");
    const uint16_t ver = detail::read_u16(frame.data() + 4);
    if (ver != kFormatVer)
        return fail("bad_version");
    const uint16_t flags = detail::read_u16(frame.data() + 6);
    const uint64_t body_len = detail::read_u64(frame.data() + 8);
    const uint64_t want_hash = detail::read_u64(frame.data() + 16);
    if (body_len != static_cast<uint64_t>(frame.size() - kFrameHeaderBytes))
        return fail("bad_length");
    std::span<const uint8_t> body = frame.subspan(kFrameHeaderBytes);
    const uint64_t got_hash = ::nola::hash::xxh64(body.data(), body.size(), 0);
    if (got_hash != want_hash)
        return fail("bad_xxh64");
    if (flags_out)
        *flags_out = flags;
    body_out = body;
    return true;
}
} // namespace nola::tlv
