// FNV-1a 64 hashing: the two offset bases, every call site's entry point, and the dead-mark key sentinel.
#include "nola_fnv.h"
#include "s2m_digest_logic.h"
#include "s2m_items_cl_logic.h"
#include "s2n_client_logic.h"
#include "s2x_modsub_logic.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++g_fail;
}

// Independent reference: the plain byte loop with the offset basis spelled out.
static uint64_t ref(const std::string &s, uint64_t h)
{
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

int main()
{
    const uint64_t kStd = 14695981039346656037ULL;
    const uint64_t kLegacy = 1469598103934665603ULL;
    check(nola::fnv::kBasis == kStd && nola::fnv::kLegacyBasis == kLegacy && nola::fnv::kPrime == 1099511628211ULL,
          "offset bases and prime are the frozen constants");
    check(kStd != kLegacy, "the two bases are different numbers");

    // Published FNV-1a 64 test vectors pin the standard basis and the byte order.
    check(nola::fnv::hash(std::string_view("")) == 0xcbf29ce484222325ULL, "standard basis: empty string");
    check(nola::fnv::hash(std::string_view("a")) == 0xaf63dc4c8601ec8cULL, "standard basis: a");
    check(nola::fnv::hash(std::string_view("foobar")) == 0x85944171f73967e8ULL, "standard basis: foobar");

    const std::vector<std::string> inputs = {
        "", "a", "foobar", std::string("\0\xff\x80z", 4), "BP_Container_C@123", std::string(300, 'q')};
    bool allStd = true, allLegacy = true, allBytes = true, allDigest = true;
    for (const std::string &s : inputs)
    {
        allStd = allStd && nola::fnv::hash(std::string_view(s)) == ref(s, kStd) && s2n_cli::fnv1a_64(s) == ref(s, kStd);
        allLegacy = allLegacy && nola::fnv::hash(std::string_view(s), nola::fnv::kLegacyBasis) == ref(s, kLegacy);
        allBytes = allBytes && nola::fnv::hash_bytes(s.data(), s.size(), nola::fnv::kLegacyBasis) == ref(s, kLegacy) &&
                   nola::fnv::hash_bytes(s.data(), s.size()) == ref(s, kStd) &&
                   x0::modsub::blob_hash(reinterpret_cast<const uint8_t *>(s.data()), s.size()) == ref(s, kLegacy);
        allDigest = allDigest && s2m::digest::fnv64_str(s) == ref(s, kLegacy) &&
                    s2m::digest::fnv64_str(s, 12345) == ref(s, 12345);
    }
    check(allStd, "standard basis: hash and s2n_cli::fnv1a_64 match the byte loop");
    check(allLegacy, "legacy basis: hash matches the byte loop");
    check(allBytes, "raw-buffer hash and modsub blob_hash match the byte loop");
    check(allDigest, "digest fnv64_str defaults to the legacy basis and chains from a seed");

    // Folding in pieces equals hashing the whole.
    {
        const std::string whole = "hello world";
        uint64_t h = nola::fnv::update(nola::fnv::kLegacyBasis, std::string_view("hello "));
        h = nola::fnv::update(h, std::string_view("world"));
        check(h == ref(whole, kLegacy), "update is incremental");
    }

    // A 64-bit value is folded little-endian, one byte at a time.
    {
        const int64_t vals[] = {0, 1, -1, 0x0123456789abcdefLL, INT64_MIN};
        bool ok = true;
        for (int64_t v : vals)
        {
            std::string bytes;
            for (int i = 0; i < 8; ++i)
                bytes.push_back(static_cast<char>(static_cast<uint64_t>(v) >> (8 * i)));
            ok = ok && s2m::digest::fnv64_i64(v, kLegacy) == ref(bytes, kLegacy) &&
                 nola::fnv::update_u64(kStd, static_cast<uint64_t>(v)) == ref(bytes, kStd);
        }
        check(ok, "update_u64 and digest fnv64_i64 fold eight little-endian bytes");
    }

    // A dead-mark key of 0 would be ignored by the compass, so a hash of 0 maps to 1 and nothing else moves.
    check(s2m_items::cl::dead_mark_key(0) == 1, "dead-mark key: a hash of 0 maps to 1");
    check(s2m_items::cl::dead_mark_key(1) == 1 &&
              s2m_items::cl::dead_mark_key(0xcbf29ce484222325ULL) == 0xcbf29ce484222325ULL &&
              s2m_items::cl::dead_mark_key(UINT64_MAX) == UINT64_MAX,
          "dead-mark key: any other hash is unchanged");
    static_assert(s2m_items::cl::dead_mark_key(0) == 1, "the sentinel is usable in constant expressions");

    std::printf("%s\n", g_fail ? "FAILED" : "ALL PASS");
    return g_fail ? 1 : 0;
}
