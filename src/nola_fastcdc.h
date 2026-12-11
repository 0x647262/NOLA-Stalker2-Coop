#pragma once
#include "nola_hash.h"
#include "nola_tlv.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nola::cdc
{
inline constexpr size_t kMinChunk = 4u * 1024u;
inline constexpr size_t kAvgChunk = 16u * 1024u;
inline constexpr size_t kMaxChunk = 64u * 1024u;
inline constexpr uint64_t kMaskS = 0x0000D90F03530000ULL; // 15 set bits in [16..47]
inline constexpr uint64_t kMaskL = 0x0000D90303530000ULL; // 13 set bits in [16..47]

inline bool ieq_ascii(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z')
            ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb)
            return false;
    }
    return true;
}

// 128-bit digest of the uncompressed save bytes, rendered as 32 lowercase hex chars: two independent xxh64
// halves (the second seeded with the 64-bit golden ratio). The game's autosave ring reuses slot GUIDs, so a
// raw-buffer digest — not the slot GUID — is what identifies a CDC base. Empty input yields an empty string.
inline std::string content_id(std::span<const uint8_t> raw)
{
    if (raw.empty())
        return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    const uint64_t half[2] = {::nola::hash::xxh64(raw.data(), raw.size(), 0),
                              ::nola::hash::xxh64(raw.data(), raw.size(), 0x9E3779B97F4A7C15ULL)};
    for (uint64_t v : half)
        for (int shift = 60; shift >= 0; shift -= 4)
            out.push_back(kHex[(v >> shift) & 0xfu]);
    return out;
}

constexpr std::array<uint64_t, 256> make_gear_table()
{
    std::array<uint64_t, 256> t{};
    uint64_t x = 0x9E3779B97F4A7C15ULL;
    for (size_t i = 0; i < 256; ++i)
    {
        x += 0x9E3779B97F4A7C15ULL;
        uint64_t z = x;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        t[i] = z ^ (z >> 31);
    }
    return t;
}

inline constexpr std::array<uint64_t, 256> kGear = make_gear_table();

struct Chunk
{
    uint64_t hash = 0;
    uint32_t offset = 0;
    uint32_t len = 0;
};

struct WorldIndex
{
    std::string hguid;
    // Content digest of `raw`; the CDC base key (the slot GUID above is reused across autosaves).
    std::string contentId;
    uint64_t rawHash64 = 0;
    std::vector<uint8_t> raw;
    std::vector<Chunk> chunks;
    std::unordered_map<uint64_t, uint32_t> byHash;
};

struct Codec
{
    std::function<bool(const std::string &raw, std::string &stream, std::string &err)> enc;
    std::function<bool(const std::string &stream, uint32_t rawSize, std::string &raw, std::string &err)> dec;
};

inline std::vector<Chunk> chunk_buffer(std::span<const uint8_t> data, size_t minSz = kMinChunk,
                                       size_t avgSz = kAvgChunk, size_t maxSz = kMaxChunk)
{
    std::vector<Chunk> out;
    if (data.empty())
        return out;
    const size_t n = data.size();
    out.reserve(n / (avgSz ? avgSz : 16384u) + 8u);
    size_t pos = 0;
    while (pos < n)
    {
        const size_t rem = n - pos;
        size_t chunkLen = rem;
        if (rem > minSz)
        {
            const size_t limMax = std::min(rem, maxSz);
            const size_t limAvg = std::min(limMax, avgSz);
            const size_t warmStart = (minSz > 64u) ? (pos + minSz - 64u) : pos;
            uint64_t h = 0;
            for (size_t k = warmStart; k < pos + minSz; ++k)
                h = (h << 1) + kGear[data[k]];
            size_t cut = limMax;
            for (size_t i = minSz; i < limAvg; ++i)
            {
                h = (h << 1) + kGear[data[pos + i]];
                if ((h & kMaskS) == 0)
                {
                    cut = i + 1;
                    break;
                }
            }
            if (cut == limMax && limAvg < limMax)
            {
                for (size_t i = limAvg; i < limMax; ++i)
                {
                    h = (h << 1) + kGear[data[pos + i]];
                    if ((h & kMaskL) == 0)
                    {
                        cut = i + 1;
                        break;
                    }
                }
            }
            chunkLen = cut;
        }
        Chunk c;
        c.offset = static_cast<uint32_t>(pos);
        c.len = static_cast<uint32_t>(chunkLen);
        c.hash = ::nola::hash::xxh64(data.data() + pos, chunkLen, 0);
        out.push_back(c);
        pos += chunkLen;
    }
    return out;
}

inline WorldIndex build_index(std::string hguid, std::vector<uint8_t> raw)
{
    WorldIndex idx;
    idx.hguid = std::move(hguid);
    idx.raw = std::move(raw);
    if (!idx.raw.empty())
    {
        idx.rawHash64 = ::nola::hash::xxh64(idx.raw.data(), idx.raw.size(), 0);
        idx.contentId = content_id(idx.raw);
    }
    idx.chunks = chunk_buffer(idx.raw);
    idx.byHash.reserve(idx.chunks.size() * 2 + 1);
    for (uint32_t i = 0; i < static_cast<uint32_t>(idx.chunks.size()); ++i)
        idx.byHash.try_emplace(idx.chunks[i].hash, i);
    return idx;
}

inline constexpr uint16_t kTagBaseHguid = 0x0001;
inline constexpr uint16_t kTagRawLen = 0x0002;
inline constexpr uint16_t kTagRawHash = 0x0003;
inline constexpr uint16_t kTagLitLen = 0x0004;
inline constexpr uint16_t kTagOps = 0x0005;
inline constexpr uint16_t kTagCompLits = 0x0006;
inline constexpr uint16_t kTagLitsCompressed = 0x0007;

struct DeltaStats
{
    size_t totalChunks = 0;
    size_t hitChunks = 0;
    size_t literalBytes = 0;
    size_t encodedLiteralBytes = 0;
};

// Packed op entry: u64 hash (8) | u32 len (4) | u32 baseOffset (4; UINT32_MAX = literal)
inline bool encode_delta(const WorldIndex &target, const WorldIndex *base, const Codec *codec,
                         std::vector<uint8_t> &outFrame, DeltaStats *statsOut = nullptr, std::string *err = nullptr)
{
    outFrame.clear();
    if (statsOut)
        *statsOut = DeltaStats{};
    const bool useBase = base != nullptr && !base->raw.empty() && !base->hguid.empty();
    // The wire base key is the content digest: slot GUIDs repeat when the game overwrites an autosave slot, so
    // two different raw buffers can share one. Legacy peers that sent a slot GUID simply mismatched the ring and
    // receive a full literal delta.
    std::string_view baseKey;
    if (base != nullptr)
        baseKey = base->contentId.empty() ? std::string_view(base->hguid) : std::string_view(base->contentId);
    std::string litBuf;
    std::vector<uint8_t> opsBuf;
    opsBuf.reserve(target.chunks.size() * 16u);
    size_t hits = 0;
    auto push_u32 = [&](uint32_t v) {
        opsBuf.push_back(static_cast<uint8_t>(v & 0xffu));
        opsBuf.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
        opsBuf.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
        opsBuf.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
    };
    auto push_u64 = [&](uint64_t v) {
        push_u32(static_cast<uint32_t>(v & 0xffffffffu));
        push_u32(static_cast<uint32_t>(v >> 32));
    };

    for (const Chunk &c : target.chunks)
    {
        uint32_t baseOff = UINT32_MAX;
        if (useBase)
        {
            if (auto it = base->byHash.find(c.hash); it != base->byHash.end())
            {
                const Chunk &bc = base->chunks[it->second];
                if (bc.len == c.len && static_cast<size_t>(bc.offset) + bc.len <= base->raw.size() &&
                    static_cast<size_t>(c.offset) + c.len <= target.raw.size() &&
                    std::memcmp(base->raw.data() + bc.offset, target.raw.data() + c.offset, c.len) == 0)
                {
                    baseOff = bc.offset;
                    ++hits;
                }
            }
        }
        if (baseOff == UINT32_MAX)
        {
            litBuf.append(reinterpret_cast<const char *>(target.raw.data() + c.offset), c.len);
        }
        push_u64(c.hash);
        push_u32(c.len);
        push_u32(baseOff);
    }

    std::string payload = litBuf;
    uint8_t compressed = 0;
    if (!litBuf.empty() && codec && codec->enc)
    {
        std::string encStr, encErr;
        if (codec->enc(litBuf, encStr, encErr) && !encStr.empty())
        {
            payload = std::move(encStr);
            compressed = 1;
        }
        else if (codec && !encErr.empty() && err)
        {
            *err = encErr;
        }
    }

    if (statsOut)
    {
        statsOut->totalChunks = target.chunks.size();
        statsOut->hitChunks = hits;
        statsOut->literalBytes = litBuf.size();
        statsOut->encodedLiteralBytes = payload.size();
    }

    ::nola::tlv::Writer w;
    if (useBase)
        w.write_str(kTagBaseHguid, baseKey);
    w.write_u32(kTagRawLen, static_cast<uint32_t>(target.raw.size()));
    w.write_u64(kTagRawHash, target.rawHash64);
    w.write_u32(kTagLitLen, static_cast<uint32_t>(litBuf.size()));
    w.write_u8(kTagLitsCompressed, compressed);
    w.write_span(kTagOps, opsBuf);
    w.write_span(kTagCompLits,
                 std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(payload.data()), payload.size()));
    outFrame = ::nola::tlv::pack_frame(w.bytes());
    return true;
}

struct DecodeStats
{
    uint32_t chunks = 0;
    uint32_t hits = 0;
    uint64_t litBytes = 0;
    bool baseHit = false;
};

inline bool decode_delta(std::span<const uint8_t> frame, std::span<const uint8_t> baseRaw,
                         std::string_view haveBaseHguid, const Codec *codec, std::vector<uint8_t> &outRaw,
                         std::string *err = nullptr, std::string *wantBaseOut = nullptr,
                         DecodeStats *statsOut = nullptr)
{
    outRaw.clear();
    std::span<const uint8_t> body;
    if (!::nola::tlv::unpack_frame(frame, body, nullptr, err))
        return false;

    std::string needBase;
    uint32_t rawLen = 0;
    uint64_t wantHash = 0;
    uint32_t litLen = 0;
    uint8_t compressed = 0;
    std::span<const uint8_t> ops;
    std::span<const uint8_t> compLits;

    ::nola::tlv::Reader r(body);
    uint16_t tag = 0;
    std::span<const uint8_t> val;
    while (r.next(tag, val))
    {
        switch (tag)
        {
        case kTagBaseHguid:
            needBase.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kTagRawLen:
            (void)::nola::tlv::Reader::as_u32(val, rawLen);
            break;
        case kTagRawHash:
            (void)::nola::tlv::Reader::as_u64(val, wantHash);
            break;
        case kTagLitLen:
            (void)::nola::tlv::Reader::as_u32(val, litLen);
            break;
        case kTagLitsCompressed:
            (void)::nola::tlv::Reader::as_u8(val, compressed);
            break;
        case kTagOps:
            ops = val;
            break;
        case kTagCompLits:
            compLits = val;
            break;
        default:
            break;
        }
    }
    if (!r.eof())
    {
        if (err)
            *err = "corrupt_delta_tlv";
        return false;
    }
    if (wantBaseOut)
        *wantBaseOut = needBase;
    if (!needBase.empty() && !ieq_ascii(needBase, haveBaseHguid))
    {
        if (err)
            *err = "base_hguid_mismatch";
        return false;
    }
    if (ops.size() % 16u != 0 || rawLen > (256u * 1024u * 1024u))
    {
        if (err)
            *err = "bad_ops_or_size";
        return false;
    }

    std::string lits;
    if (litLen > 0)
    {
        if (compressed)
        {
            if (!codec || !codec->dec)
            {
                if (err)
                    *err = "missing_codec";
                return false;
            }
            std::string compStr(reinterpret_cast<const char *>(compLits.data()), compLits.size());
            std::string decErr;
            if (!codec->dec(compStr, litLen, lits, decErr) || lits.size() != litLen)
            {
                if (err)
                    *err = decErr.empty() ? "literal_decompress_failed" : decErr;
                return false;
            }
        }
        else
        {
            if (compLits.size() != litLen)
            {
                if (err)
                    *err = "literal_size_mismatch";
                return false;
            }
            lits.assign(reinterpret_cast<const char *>(compLits.data()), compLits.size());
        }
    }

    outRaw.resize(rawLen);
    size_t outOff = 0;
    size_t litOff = 0;
    auto rd_u32 = [](const uint8_t *p) -> uint32_t {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    };
    const size_t nOps = ops.size() / 16u;
    uint32_t hits = 0;
    for (size_t i = 0; i < nOps; ++i)
    {
        const uint8_t *e = ops.data() + i * 16u;
        const uint32_t clen = rd_u32(e + 8);
        const uint32_t baseOff = rd_u32(e + 12);
        if (outOff + clen > outRaw.size())
        {
            if (err)
                *err = "out_overflow";
            return false;
        }
        if (baseOff != UINT32_MAX)
        {
            ++hits;
            if (static_cast<size_t>(baseOff) + clen > baseRaw.size())
            {
                if (err)
                    *err = "base_oob";
                return false;
            }
            std::memcpy(outRaw.data() + outOff, baseRaw.data() + baseOff, clen);
        }
        else
        {
            if (litOff + clen > lits.size())
            {
                if (err)
                    *err = "lit_oob";
                return false;
            }
            std::memcpy(outRaw.data() + outOff, lits.data() + litOff, clen);
            litOff += clen;
        }
        outOff += clen;
    }
    if (outOff != rawLen || litOff != lits.size())
    {
        if (err)
            *err = "reconstruction_length_mismatch";
        return false;
    }
    const uint64_t gotHash = outRaw.empty() ? 0ULL : ::nola::hash::xxh64(outRaw.data(), outRaw.size(), 0);
    if (gotHash != wantHash)
    {
        if (err)
            *err = "reconstructed_hash_mismatch";
        return false;
    }
    if (statsOut)
    {
        statsOut->chunks = static_cast<uint32_t>(nOps);
        statsOut->hits = hits;
        statsOut->litBytes = litOff;
        statsOut->baseHit = hits > 0;
    }
    return true;
}
} // namespace nola::cdc
