#pragma once
// FNV-1a 64-bit byte hashing. Header-only with no engine or OS dependencies.
//
// Two offset bases are in use and both are frozen, because the hashes are stored on disk or sent on the wire:
//   kBasis       the standard FNV-1a 64 offset basis.
//   kLegacyBasis the same digits with the last one dropped. Package, blob, digest and write-readback hashes use it.
// The bases give different hashes for the same bytes. Pass the one the data format was written with.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace nola::fnv
{
inline constexpr uint64_t kBasis = 14695981039346656037ull;
inline constexpr uint64_t kLegacyBasis = 1469598103934665603ull;
inline constexpr uint64_t kPrime = 1099511628211ull;

// Folds `data` into the running hash `h`.
constexpr uint64_t update(uint64_t h, std::span<const uint8_t> data) noexcept
{
    for (uint8_t b : data)
    {
        h ^= b;
        h *= kPrime;
    }
    return h;
}

constexpr uint64_t update(uint64_t h, std::string_view s) noexcept
{
    for (unsigned char c : s)
    {
        h ^= c;
        h *= kPrime;
    }
    return h;
}

// Folds the 8 bytes of `v`, least significant first.
constexpr uint64_t update_u64(uint64_t h, uint64_t v) noexcept
{
    for (int i = 0; i < 8; ++i)
    {
        h ^= static_cast<uint8_t>(v >> (8 * i));
        h *= kPrime;
    }
    return h;
}

constexpr uint64_t hash(std::span<const uint8_t> data, uint64_t basis = kBasis) noexcept
{
    return update(basis, data);
}

constexpr uint64_t hash(std::string_view s, uint64_t basis = kBasis) noexcept
{
    return update(basis, s);
}

// Raw-buffer form.
inline uint64_t hash_bytes(const void *data, size_t n, uint64_t basis = kBasis) noexcept
{
    return update(basis, std::span<const uint8_t>(static_cast<const uint8_t *>(data), n));
}
} // namespace nola::fnv
