#pragma once
// Minimal XXH64 (streaming + one-shot) for the build ID and the mod-set digest.
// Header-only so the adapter and any test can use it without a new TU.
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

namespace nola::hash
{
    constexpr uint64_t P1 = 11400714785074694791ULL;
    constexpr uint64_t P2 = 14029467366897019727ULL;
    constexpr uint64_t P3 = 1609587929392839161ULL;
    constexpr uint64_t P4 = 9650029242287828579ULL;
    constexpr uint64_t P5 = 2870177450012600261ULL;

    inline uint64_t read64(const void* p)
    {
        uint64_t v;
        std::memcpy(&v, p, 8);
        return v;
    }
    inline uint32_t read32(const void* p)
    {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }
    inline uint64_t round64(uint64_t acc, uint64_t input) { return std::rotl(acc + input * P2, 31) * P1; }
    inline uint64_t merge64(uint64_t acc, uint64_t val) { return (acc ^ round64(0, val)) * P1 + P4; }

    class Xxh64
    {
      public:
        explicit Xxh64(uint64_t seed = 0) { reset(seed); }
        void reset(uint64_t seed = 0)
        {
            v1_ = seed + P1 + P2;
            v2_ = seed + P2;
            v3_ = seed;
            v4_ = seed - P1;
            total_ = 0;
            mem_ = 0;
        }
        void update(const void* data, size_t len)
        {
            if (!len || !data) return;
            const uint8_t* p = static_cast<const uint8_t*>(data);
            total_ += len;
            if (len < 32 - mem_)
            {
                std::memcpy(buf_ + mem_, p, len);
                mem_ += len;
                return;
            }
            if (mem_)
            {
                const size_t fill = 32 - mem_;
                std::memcpy(buf_ + mem_, p, fill);
                consume(buf_);
                p += fill;
                len -= fill;
                mem_ = 0;
            }
            while (len >= 32)
            {
                consume(p);
                p += 32;
                len -= 32;
            }
            if (len)
            {
                std::memcpy(buf_, p, len);
                mem_ = len;
            }
        }
        void update(std::span<const uint8_t> data) { update(data.data(), data.size()); }
        void update(std::string_view sv) { update(sv.data(), sv.size()); }
        uint64_t digest() const
        {
            uint64_t h;
            if (total_ >= 32) h = std::rotl(v1_, 1) + std::rotl(v2_, 7) + std::rotl(v3_, 12) + std::rotl(v4_, 18);
            else h = v3_ + P5;
            if (total_ >= 32)
            {
                h = merge64(h, v1_);
                h = merge64(h, v2_);
                h = merge64(h, v3_);
                h = merge64(h, v4_);
            }
            h += total_;
            const uint8_t* p = buf_;
            const uint8_t* end = buf_ + mem_;
            while (p + 8 <= end)
            {
                h ^= round64(0, read64(p));
                h = std::rotl(h, 27) * P1 + P4;
                p += 8;
            }
            if (p + 4 <= end)
            {
                h ^= (uint64_t)read32(p) * P1;
                h = std::rotl(h, 23) * P2 + P3;
                p += 4;
            }
            while (p < end)
            {
                h ^= (uint64_t)(*p) * P5;
                h = std::rotl(h, 11) * P1;
                ++p;
            }
            h ^= h >> 33;
            h *= P2;
            h ^= h >> 29;
            h *= P3;
            h ^= h >> 32;
            return h;
        }

      private:
        void consume(const uint8_t* p)
        {
            v1_ = round64(v1_, read64(p));
            v2_ = round64(v2_, read64(p + 8));
            v3_ = round64(v3_, read64(p + 16));
            v4_ = round64(v4_, read64(p + 24));
        }
        uint64_t v1_ = 0, v2_ = 0, v3_ = 0, v4_ = 0, total_ = 0;
        uint8_t buf_[32] = {};
        size_t mem_ = 0;
    };

    inline uint64_t xxh64(const void* data, size_t len, uint64_t seed = 0)
    {
        Xxh64 h(seed);
        h.update(data, len);
        return h.digest();
    }
    inline uint64_t xxh64(const char* s) { return xxh64(s, s ? std::strlen(s) : 0); }
    inline std::string hex64(uint64_t v)
    {
        char b[17];
        std::snprintf(b, sizeof b, "%016llX", (unsigned long long)v);
        return std::string(b);
    }
}
