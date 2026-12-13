#pragma once
#include "nola_hash.h"
#include "nola_tlv.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace s2m_vault::meta
{
inline constexpr uint16_t kSecHeader = 0x0001;
inline constexpr uint16_t kSecWorld = 0x0002;
inline constexpr uint16_t kSecPlayer = 0x0003;

inline constexpr uint16_t kHdrHguid = 0x0001;
inline constexpr uint16_t kHdrCid = 0x0002;
inline constexpr uint16_t kHdrKh = 0x0003;
inline constexpr uint16_t kHdrUnixMs = 0x0004;
inline constexpr uint16_t kHdrPakSig = 0x0005;
inline constexpr uint16_t kHdrModManifest = 0x0006;
inline constexpr uint16_t kHdrHostCkey = 0x0007;
// Identity of the save an envelope was written for (optional; an envelope without them still decodes):
//   kHdrEnqSeq: per-process enqueue sequence of the save write this envelope belongs to.
//   kHdrSavSize/kHdrSavMtimeMs/kHdrSavHash: size, write time (unix ms) and xxh64 of Data\<hguid>.sav, stamped once
//   that file has landed on disk.
inline constexpr uint16_t kHdrEnqSeq = 0x0008;
inline constexpr uint16_t kHdrSavSize = 0x0009;
inline constexpr uint16_t kHdrSavMtimeMs = 0x000A;
inline constexpr uint16_t kHdrSavHash = 0x000B;

inline constexpr uint16_t kWldSharedStash = 0x0001;
inline constexpr uint16_t kWldLootTaken = 0x0002;
inline constexpr uint16_t kWldArtTaken = 0x0003;
inline constexpr uint16_t kWldStashOps = 0x0004;
inline constexpr uint16_t kWldQuestLog = 0x0005;
inline constexpr uint16_t kWldRwLedger = 0x0006;
inline constexpr uint16_t kWldBlkLedger = 0x0007;
inline constexpr uint16_t kWldDobjBroken = 0x0008;
inline constexpr uint16_t kWldModKv = 0x0009;
// "1" when the shared-stash payload descends from a capture of the Host's own container; absent otherwise.
inline constexpr uint16_t kWldStashHostBase = 0x000A;
// Hot-reload handoff only: the payload's version counter, and "1" when the Host's container already holds it.
inline constexpr uint16_t kWldStashVer = 0x000B;
inline constexpr uint16_t kWldStashApplied = 0x000C;

inline constexpr uint16_t kPlrCkey = 0x0001;
inline constexpr uint16_t kPlrLegacyCkey = 0x0002;
inline constexpr uint16_t kPlrFirstKh = 0x0003;
inline constexpr uint16_t kPlrLatestKh = 0x0004;
inline constexpr uint16_t kPlrX = 0x0005;
inline constexpr uint16_t kPlrY = 0x0006;
inline constexpr uint16_t kPlrZ = 0x0007;
inline constexpr uint16_t kPlrYaw = 0x0008;
inline constexpr uint16_t kPlrHp = 0x0009;
inline constexpr uint16_t kPlrBleeding = 0x000A;
inline constexpr uint16_t kPlrRadiation = 0x000B;
inline constexpr uint16_t kPlrHunger = 0x000C;
inline constexpr uint16_t kPlrSleepiness = 0x000D;
inline constexpr uint16_t kPlrThirst = 0x000E;
inline constexpr uint16_t kPlrMoney = 0x000F;
inline constexpr uint16_t kPlrActiveHandSlot = 0x0010;
inline constexpr uint16_t kPlrWornItem = 0x0011;
inline constexpr uint16_t kPlrPackItem = 0x0012;
inline constexpr uint16_t kPlrTakenMine = 0x0013;
inline constexpr uint16_t kPlrQshareMine = 0x0014;
inline constexpr uint16_t kPlrModBlobs = 0x0015;
inline constexpr uint16_t kPlrModKv = 0x0016;
inline constexpr uint16_t kPlrLegacyV1 = 0x0017;
inline constexpr uint16_t kPlrSeq = 0x0018;
// Optional: the player's four quickslot SIDs as a nested record (item tag = slot index 1..4, an absent index is an
// empty slot). Present only when the quickslots were read; older readers skip the tag.
inline constexpr uint16_t kPlrQuick = 0x0019;

inline constexpr uint16_t kItSlot = 0x0001;
inline constexpr uint16_t kItCount = 0x0002;
inline constexpr uint16_t kItEnc = 0x0003;

inline constexpr uint16_t kPkgDeltas = 0x0010;
inline constexpr uint16_t kPkgCid = 0x0011;
inline constexpr uint16_t kPkgKh = 0x0012;
inline constexpr uint16_t kPkgHs = 0x0013;
inline constexpr uint16_t kPkgHostPosX = 0x0014;
inline constexpr uint16_t kPkgHostPosY = 0x0015;
inline constexpr uint16_t kPkgHostPosZ = 0x0016;
inline constexpr uint16_t kPkgHasHostPos = 0x0017;
inline constexpr uint16_t kPkgHguid = 0x0018;
inline constexpr uint16_t kPkgEnv = 0x0019;

struct EnvHeader
{
    std::string hguid;
    std::string cid;
    int32_t kh = -1;
    // Wall time of the enqueue (unix ms) for envelopes that carry enq_seq. Envelopes from older builds (no enq_seq)
    // hold a constant that is unrelated to the write time; never compare it with a file time.
    uint64_t unix_ms = 0;
    std::string pak_sig;
    std::string mod_manifest;
    std::string host_ckey;
    uint64_t enq_seq = 0;
    uint64_t sav_size = 0;
    uint64_t sav_mtime_ms = 0; // 0 = not stamped
    uint64_t sav_hash = 0;

    bool stamped() const
    {
        return sav_mtime_ms != 0;
    }
};

struct EnvWorld
{
    std::string shared_stash;
    bool stash_host_base = false;
    uint64_t stash_ver = 0;
    bool stash_applied = false;
    std::string loot_taken;
    std::string art_taken;
    std::string world_stash_ops;
    std::string quest_log;
    std::string rw_ledger;
    std::string blk_ledger;
    std::vector<std::string> dobj_broken;
    std::string world_mod_kv;
};

struct EnvWornItem
{
    int32_t slot = 0;
    int64_t stack_count = 1;
    std::string enc_sid;
};

struct EnvPackItem
{
    int64_t count = 1;
    std::string enc_sid;
};

struct EnvPlayer
{
    std::string ckey;
    std::string legacy_ckey;
    int32_t first_kh = -1;
    int32_t latest_kh = -1;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    float yaw = 0.0f;
    float hp = 100.0f;
    float bleeding = 0.0f;
    float radiation = 0.0f;
    float hunger = 0.0f;
    float sleepiness = 0.0f;
    float thirst = -1.0f;
    int64_t money = 0;
    int32_t active_hand_slot = -1;
    std::vector<EnvWornItem> worn;
    std::vector<EnvPackItem> pack;
    std::string taken_mine;
    std::string qshare_mine;
    std::string player_mod_blobs;
    std::string player_mod_kv;
    std::string legacy_v1_payload;
    uint64_t seq = 0;
    // Quickslot SIDs (an empty string is an empty slot). Meaningful only when quick_known: a record written before
    // the quickslots were captured says nothing about them, which is different from "all four slots empty".
    std::array<std::string, 4> quick;
    bool quick_known = false;
};

struct EnvEnvelope
{
    EnvHeader header;
    EnvWorld world;
    std::map<std::string, EnvPlayer> players;
};

inline std::vector<uint8_t> encode_player_blob(const EnvPlayer &p)
{
    ::nola::tlv::Writer pw;
    if (!p.ckey.empty())
        pw.write_str(kPlrCkey, p.ckey);
    if (!p.legacy_ckey.empty())
        pw.write_str(kPlrLegacyCkey, p.legacy_ckey);
    pw.write_i32(kPlrFirstKh, p.first_kh);
    pw.write_i32(kPlrLatestKh, p.latest_kh);
    pw.write_f64(kPlrX, p.x);
    pw.write_f64(kPlrY, p.y);
    pw.write_f64(kPlrZ, p.z);
    pw.write_f32(kPlrYaw, p.yaw);
    pw.write_f32(kPlrHp, p.hp);
    pw.write_f32(kPlrBleeding, p.bleeding);
    pw.write_f32(kPlrRadiation, p.radiation);
    pw.write_f32(kPlrHunger, p.hunger);
    pw.write_f32(kPlrSleepiness, p.sleepiness);
    pw.write_f32(kPlrThirst, p.thirst);
    pw.write_i64(kPlrMoney, p.money);
    pw.write_i32(kPlrActiveHandSlot, p.active_hand_slot);
    pw.write_u64(kPlrSeq, p.seq);
    if (p.quick_known)
    {
        ::nola::tlv::Writer qw;
        for (size_t i = 0; i < p.quick.size(); ++i)
            if (!p.quick[i].empty())
                qw.write_str(static_cast<uint16_t>(i + 1), p.quick[i]);
        pw.write_span(kPlrQuick, qw.bytes());
    }
    for (const EnvWornItem &wi : p.worn)
    {
        ::nola::tlv::Writer iw;
        iw.write_i32(kItSlot, wi.slot);
        iw.write_i64(kItCount, wi.stack_count);
        iw.write_str(kItEnc, wi.enc_sid);
        pw.write_span(kPlrWornItem, iw.bytes());
    }
    for (const EnvPackItem &pi : p.pack)
    {
        ::nola::tlv::Writer iw;
        iw.write_i64(kItCount, pi.count);
        iw.write_str(kItEnc, pi.enc_sid);
        pw.write_span(kPlrPackItem, iw.bytes());
    }
    if (!p.taken_mine.empty())
        pw.write_str(kPlrTakenMine, p.taken_mine);
    if (!p.qshare_mine.empty())
        pw.write_str(kPlrQshareMine, p.qshare_mine);
    if (!p.player_mod_blobs.empty())
        pw.write_str(kPlrModBlobs, p.player_mod_blobs);
    if (!p.player_mod_kv.empty())
        pw.write_str(kPlrModKv, p.player_mod_kv);
    if (!p.legacy_v1_payload.empty())
        pw.write_str(kPlrLegacyV1, p.legacy_v1_payload);
    return pw.take();
}

inline bool decode_player_blob(std::span<const uint8_t> buf, EnvPlayer &p)
{
    p = EnvPlayer{};
    ::nola::tlv::Reader r(buf);
    uint16_t tag = 0;
    std::span<const uint8_t> val;
    while (r.next(tag, val))
    {
        switch (tag)
        {
        case kPlrCkey:
            p.ckey.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kPlrLegacyCkey:
            p.legacy_ckey.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kPlrFirstKh:
            (void)::nola::tlv::Reader::as_i32(val, p.first_kh);
            break;
        case kPlrLatestKh:
            (void)::nola::tlv::Reader::as_i32(val, p.latest_kh);
            break;
        case kPlrX:
            (void)::nola::tlv::Reader::as_f64(val, p.x);
            break;
        case kPlrY:
            (void)::nola::tlv::Reader::as_f64(val, p.y);
            break;
        case kPlrZ:
            (void)::nola::tlv::Reader::as_f64(val, p.z);
            break;
        case kPlrYaw:
            (void)::nola::tlv::Reader::as_f32(val, p.yaw);
            break;
        case kPlrHp:
            (void)::nola::tlv::Reader::as_f32(val, p.hp);
            break;
        case kPlrBleeding:
            (void)::nola::tlv::Reader::as_f32(val, p.bleeding);
            break;
        case kPlrRadiation:
            (void)::nola::tlv::Reader::as_f32(val, p.radiation);
            break;
        case kPlrHunger:
            (void)::nola::tlv::Reader::as_f32(val, p.hunger);
            break;
        case kPlrSleepiness:
            (void)::nola::tlv::Reader::as_f32(val, p.sleepiness);
            break;
        case kPlrThirst:
            (void)::nola::tlv::Reader::as_f32(val, p.thirst);
            break;
        case kPlrMoney:
            (void)::nola::tlv::Reader::as_i64(val, p.money);
            break;
        case kPlrActiveHandSlot:
            (void)::nola::tlv::Reader::as_i32(val, p.active_hand_slot);
            break;
        case kPlrSeq:
            (void)::nola::tlv::Reader::as_u64(val, p.seq);
            break;
        case kPlrQuick: {
            std::array<std::string, 4> q;
            ::nola::tlv::Reader qr(val);
            uint16_t qtag = 0;
            std::span<const uint8_t> qval;
            while (qr.next(qtag, qval))
                if (qtag >= 1 && qtag <= q.size())
                    q[qtag - 1].assign(::nola::tlv::Reader::as_str(qval));
            if (qr.eof())
            {
                p.quick = std::move(q);
                p.quick_known = true;
            }
            break;
        }
        case kPlrWornItem: {
            EnvWornItem wi;
            ::nola::tlv::Reader ir(val);
            uint16_t itag = 0;
            std::span<const uint8_t> ival;
            while (ir.next(itag, ival))
            {
                if (itag == kItSlot)
                    (void)::nola::tlv::Reader::as_i32(ival, wi.slot);
                else if (itag == kItCount)
                    (void)::nola::tlv::Reader::as_i64(ival, wi.stack_count);
                else if (itag == kItEnc)
                    wi.enc_sid.assign(::nola::tlv::Reader::as_str(ival));
            }
            if (ir.eof() && !wi.enc_sid.empty())
                p.worn.push_back(std::move(wi));
            break;
        }
        case kPlrPackItem: {
            EnvPackItem pi;
            ::nola::tlv::Reader ir(val);
            uint16_t itag = 0;
            std::span<const uint8_t> ival;
            while (ir.next(itag, ival))
            {
                if (itag == kItCount)
                    (void)::nola::tlv::Reader::as_i64(ival, pi.count);
                else if (itag == kItEnc)
                    pi.enc_sid.assign(::nola::tlv::Reader::as_str(ival));
            }
            if (ir.eof() && !pi.enc_sid.empty())
                p.pack.push_back(std::move(pi));
            break;
        }
        case kPlrTakenMine:
            p.taken_mine.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kPlrQshareMine:
            p.qshare_mine.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kPlrModBlobs:
            p.player_mod_blobs.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kPlrModKv:
            p.player_mod_kv.assign(::nola::tlv::Reader::as_str(val));
            break;
        case kPlrLegacyV1:
            p.legacy_v1_payload.assign(::nola::tlv::Reader::as_str(val));
            break;
        default:
            break;
        }
    }
    return r.eof();
}

// One mod record of a player_mod_blobs / V1 text: ";M|<class>|bin|<b64>".
struct ModRecordRef
{
    std::string_view cls;
    std::string_view rec; // without the leading ';'
};

inline std::vector<ModRecordRef> split_mod_records(std::string_view blobs)
{
    std::vector<ModRecordRef> out;
    size_t at = 0;
    while (at <= blobs.size())
    {
        const size_t e = blobs.find(';', at);
        const std::string_view rec = blobs.substr(at, e == std::string_view::npos ? std::string_view::npos : e - at);
        at = e == std::string_view::npos ? blobs.size() + 1 : e + 1;
        if (rec.size() < 4 || rec[0] != 'M' || rec[1] != '|')
            continue;
        const size_t c = rec.find('|', 2);
        if (c == std::string_view::npos || c == 2)
            continue;
        out.push_back({rec.substr(2, c - 2), rec});
    }
    return out;
}

// The ";M|..." records of a legacy V1 loadout text, in order.
inline std::string v1_mod_records(std::string_view payload)
{
    std::string out;
    for (const auto &r : split_mod_records(payload))
    {
        out += ';';
        out += r.rec;
    }
    return out;
}

// Folds `src` records into `dst` per class: a class present in both takes the `src` record, classes only in `dst`
// stay (the V1 text drops entries over its size cap, the binary blob keeps them), new classes are appended.
// Returns how many classes changed.
inline size_t merge_mod_records(std::string &dst, std::string_view src)
{
    size_t changed = 0;
    for (const auto &s : split_mod_records(src))
    {
        const auto cur = split_mod_records(dst);
        const auto hit = std::find_if(cur.begin(), cur.end(), [&](const ModRecordRef &c) { return c.cls == s.cls; });
        if (hit == cur.end())
        {
            dst += ';';
            dst += s.rec;
            ++changed;
            continue;
        }
        if (hit->rec == s.rec)
            continue;
        const size_t off = static_cast<size_t>(hit->rec.data() - dst.data());
        dst.replace(off, hit->rec.size(), s.rec);
        ++changed;
    }
    return changed;
}

// Folds a legacy loadout text ("V1|<money>|<hp>;W|<slot>|<enc>[|<n>];I|<n>|<enc>;M|<class>|bin|<b64>...") into the
// structured fields a restore reads (money, hp, worn, pack). Other fields (position, vitals, KV, taken lists) are
// left alone. Mod records fill player_mod_blobs only while it is empty: the loadout text caps the mod bytes lower
// than the binary blob does, so an existing blob stays authoritative. Returns false when `payload` is not V1.
inline bool apply_v1_loadout(std::string_view payload, EnvPlayer &p)
{
    auto fields = [](std::string_view s) {
        std::vector<std::string_view> f;
        size_t b = 0;
        for (;;)
        {
            const size_t e = s.find('|', b);
            f.push_back(s.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b));
            if (e == std::string_view::npos)
                break;
            b = e + 1;
        }
        return f;
    };
    auto toI64 = [](std::string_view s, int64_t &out) {
        const char *const begin = s.data();
        const char *const end = begin + s.size();
        const auto [ptr, ec] = std::from_chars(begin, end, out);
        return ec == std::errc() && ptr == end;
    };
    size_t at = 0;
    bool first = true;
    int64_t money = 0, hp = 0;
    bool haveMoney = false, haveHp = false;
    std::vector<EnvWornItem> worn;
    std::vector<EnvPackItem> pack;
    std::string mods;
    while (at <= payload.size())
    {
        const size_t e = payload.find(';', at);
        const std::string_view rec = payload.substr(at, e == std::string_view::npos ? std::string_view::npos : e - at);
        at = e == std::string_view::npos ? payload.size() + 1 : e + 1;
        const std::vector<std::string_view> f = fields(rec);
        if (first)
        {
            first = false;
            if (f.size() < 2 || f[0] != "V1")
                return false;
            haveMoney = toI64(f[1], money);
            haveHp = f.size() >= 3 && toI64(f[2], hp);
            continue;
        }
        if (f.size() < 3 || f[2].empty())
            continue;
        if (f[0] == "W")
        {
            int64_t slot = 0, n = 1;
            if (!toI64(f[1], slot) || slot < 1 || slot > 16)
                continue;
            if (f.size() >= 4 && toI64(f[3], n) && n < 1)
                n = 1;
            worn.push_back({static_cast<int32_t>(slot), n, std::string(f[2])});
        }
        else if (f[0] == "I")
        {
            int64_t n = 0;
            if (toI64(f[1], n) && n > 0)
                pack.push_back({n, std::string(f[2])});
        }
        else if (f[0] == "M" && f.size() >= 4)
        {
            mods += ';';
            mods += rec;
        }
    }
    if (haveMoney)
        p.money = money;
    if (haveHp)
        p.hp = static_cast<float>(hp);
    p.worn = std::move(worn);
    p.pack = std::move(pack);
    if (p.player_mod_blobs.empty())
        p.player_mod_blobs = std::move(mods);
    return true;
}

// Serializes `env` with `hdr` in place of env.header (lets a writer add the save stamp without copying the body).
inline std::vector<uint8_t> encode_envelope_with_header(const EnvEnvelope &env, const EnvHeader &hdr)
{
    ::nola::tlv::Writer top;

    {
        ::nola::tlv::Writer hw;
        if (!hdr.hguid.empty())
            hw.write_str(kHdrHguid, hdr.hguid);
        if (!hdr.cid.empty())
            hw.write_str(kHdrCid, hdr.cid);
        hw.write_i32(kHdrKh, hdr.kh);
        hw.write_u64(kHdrUnixMs, hdr.unix_ms);
        if (!hdr.pak_sig.empty())
            hw.write_str(kHdrPakSig, hdr.pak_sig);
        if (!hdr.mod_manifest.empty())
            hw.write_str(kHdrModManifest, hdr.mod_manifest);
        if (!hdr.host_ckey.empty())
            hw.write_str(kHdrHostCkey, hdr.host_ckey);
        if (hdr.enq_seq != 0)
            hw.write_u64(kHdrEnqSeq, hdr.enq_seq);
        if (hdr.stamped())
        {
            hw.write_u64(kHdrSavSize, hdr.sav_size);
            hw.write_u64(kHdrSavMtimeMs, hdr.sav_mtime_ms);
            hw.write_u64(kHdrSavHash, hdr.sav_hash);
        }
        top.write_span(kSecHeader, hw.bytes());
    }

    {
        ::nola::tlv::Writer ww;
        if (!env.world.shared_stash.empty())
            ww.write_str(kWldSharedStash, env.world.shared_stash);
        if (!env.world.loot_taken.empty())
            ww.write_str(kWldLootTaken, env.world.loot_taken);
        if (!env.world.art_taken.empty())
            ww.write_str(kWldArtTaken, env.world.art_taken);
        if (!env.world.world_stash_ops.empty())
            ww.write_str(kWldStashOps, env.world.world_stash_ops);
        if (!env.world.quest_log.empty())
            ww.write_str(kWldQuestLog, env.world.quest_log);
        if (!env.world.rw_ledger.empty())
            ww.write_str(kWldRwLedger, env.world.rw_ledger);
        if (!env.world.blk_ledger.empty())
            ww.write_str(kWldBlkLedger, env.world.blk_ledger);
        for (const std::string &k : env.world.dobj_broken)
            ww.write_str(kWldDobjBroken, k);
        if (!env.world.world_mod_kv.empty())
            ww.write_str(kWldModKv, env.world.world_mod_kv);
        if (env.world.stash_host_base)
            ww.write_str(kWldStashHostBase, "1");
        if (env.world.stash_ver != 0)
            ww.write_str(kWldStashVer, std::to_string(env.world.stash_ver));
        if (env.world.stash_applied)
            ww.write_str(kWldStashApplied, "1");
        top.write_span(kSecWorld, ww.bytes());
    }

    for (const auto &kv : env.players)
    {
        EnvPlayer p = kv.second;
        if (p.ckey.empty())
            p.ckey = kv.first;
        top.write_span(kSecPlayer, encode_player_blob(p));
    }

    return ::nola::tlv::pack_frame(top.bytes());
}

inline std::vector<uint8_t> encode_envelope(const EnvEnvelope &env)
{
    return encode_envelope_with_header(env, env.header);
}

enum class MetaErrCode : uint8_t
{
    CorruptFrame,
    CorruptHeader,
    CorruptWorld,
    CorruptPlayer,
    BadMagic,
    TruncatedFrame,
    UnsupportedVersion,
    ChecksumMismatch,
};
struct MetaErr
{
    MetaErrCode code = MetaErrCode::CorruptFrame;
    std::string detail;
};

// Maps nola::tlv::unpack_frame error strings onto MetaErrCode.
inline MetaErrCode frame_err_code(std::string_view err)
{
    if (err == "bad_magic")
        return MetaErrCode::BadMagic;
    if (err == "bad_version")
        return MetaErrCode::UnsupportedVersion;
    if (err == "bad_xxh64")
        return MetaErrCode::ChecksumMismatch;
    if (err == "truncated_header" || err == "bad_length")
        return MetaErrCode::TruncatedFrame;
    return MetaErrCode::CorruptFrame;
}

inline auto decode_envelope_expected(std::span<const uint8_t> frame) -> std::expected<EnvEnvelope, MetaErr>
{
    EnvEnvelope out{};
    std::span<const uint8_t> body;
    std::string err;
    if (!::nola::tlv::unpack_frame(frame, body, nullptr, &err))
        return std::unexpected(MetaErr{frame_err_code(err), err});

    ::nola::tlv::Reader r(body);
    uint16_t sec = 0;
    std::span<const uint8_t> sval;
    while (r.next(sec, sval))
    {
        switch (sec)
        {
        case kSecHeader: {
            ::nola::tlv::Reader hr(sval);
            uint16_t tag = 0;
            std::span<const uint8_t> val;
            while (hr.next(tag, val))
            {
                switch (tag)
                {
                case kHdrHguid:
                    out.header.hguid.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kHdrCid:
                    out.header.cid.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kHdrKh:
                    (void)::nola::tlv::Reader::as_i32(val, out.header.kh);
                    break;
                case kHdrUnixMs:
                    (void)::nola::tlv::Reader::as_u64(val, out.header.unix_ms);
                    break;
                case kHdrPakSig:
                    out.header.pak_sig.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kHdrModManifest:
                    out.header.mod_manifest.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kHdrHostCkey:
                    out.header.host_ckey.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kHdrEnqSeq:
                    (void)::nola::tlv::Reader::as_u64(val, out.header.enq_seq);
                    break;
                case kHdrSavSize:
                    (void)::nola::tlv::Reader::as_u64(val, out.header.sav_size);
                    break;
                case kHdrSavMtimeMs:
                    (void)::nola::tlv::Reader::as_u64(val, out.header.sav_mtime_ms);
                    break;
                case kHdrSavHash:
                    (void)::nola::tlv::Reader::as_u64(val, out.header.sav_hash);
                    break;
                default:
                    break;
                }
            }
            if (!hr.eof())
                return std::unexpected(MetaErr{MetaErrCode::CorruptHeader, "corrupt_header_section"});
            break;
        }
        case kSecWorld: {
            ::nola::tlv::Reader wr(sval);
            uint16_t tag = 0;
            std::span<const uint8_t> val;
            while (wr.next(tag, val))
            {
                switch (tag)
                {
                case kWldSharedStash:
                    out.world.shared_stash.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldLootTaken:
                    out.world.loot_taken.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldArtTaken:
                    out.world.art_taken.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldStashOps:
                    out.world.world_stash_ops.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldQuestLog:
                    out.world.quest_log.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldRwLedger:
                    out.world.rw_ledger.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldBlkLedger:
                    out.world.blk_ledger.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldDobjBroken:
                    out.world.dobj_broken.emplace_back(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldModKv:
                    out.world.world_mod_kv.assign(::nola::tlv::Reader::as_str(val));
                    break;
                case kWldStashHostBase:
                    out.world.stash_host_base = ::nola::tlv::Reader::as_str(val) == "1";
                    break;
                case kWldStashVer:
                    out.world.stash_ver =
                        std::strtoull(std::string(::nola::tlv::Reader::as_str(val)).c_str(), nullptr, 10);
                    break;
                case kWldStashApplied:
                    out.world.stash_applied = ::nola::tlv::Reader::as_str(val) == "1";
                    break;
                default:
                    break;
                }
            }
            if (!wr.eof())
                return std::unexpected(MetaErr{MetaErrCode::CorruptWorld, "corrupt_world_section"});
            break;
        }
        case kSecPlayer: {
            EnvPlayer p;
            if (!decode_player_blob(sval, p))
                return std::unexpected(MetaErr{MetaErrCode::CorruptPlayer, "corrupt_player_section"});
            if (!p.ckey.empty())
                out.players[p.ckey] = std::move(p);
            break;
        }
        default:
            break;
        }
    }
    if (!r.eof())
        return std::unexpected(MetaErr{MetaErrCode::CorruptFrame, "corrupt_top_frame"});
    return out;
}

inline bool decode_envelope(std::span<const uint8_t> frame, EnvEnvelope &out, std::string *err = nullptr)
{
    auto r = decode_envelope_expected(frame);
    if (!r)
    {
        out = EnvEnvelope{};
        if (err)
            *err = r.error().detail;
        return false;
    }
    out = std::move(*r);
    return true;
}

// ---- Is this NolaMeta the one written for the Data\<hguid>.sav now on disk? ---------------------------------
// The game reuses a slot GUID when it overwrites a save, so a NolaMeta named after the GUID can belong to an older
// version of the slot. Three proofs, strongest first:
//  * stamped: size/mtime/hash of the .sav, recorded once that file had landed (the enqueue runs before the write,
//    so it cannot stamp);
//  * enqueue-written but not yet stamped (enq_seq != 0): the envelope's own enqueue time against the .sav write
//    time. The meta file's mtime is not used here: it is written asynchronously and can land after the .sav;
//  * legacy (no enq_seq, written by older builds): the slot was not overwritten after the meta was written, i.e.
//    the .sav write time is not later than the meta file's write time (plus a small slack).
inline constexpr uint64_t kStampSlackMs = 2000;         // clock + filesystem timestamp granularity
inline constexpr uint64_t kStampWriteWindowMs = 120000; // longest enqueue -> .sav landed gap accepted
inline constexpr uint64_t kLegacySlackMs = 5000;        // .sav may be this much newer than a legacy meta file

// True when a .sav written at savMtimeMs can be the write that followed an enqueue at enqueueUnixMs.
inline bool sav_mtime_in_window(uint64_t enqueueUnixMs, uint64_t savMtimeMs)
{
    const uint64_t lo = enqueueUnixMs > kStampSlackMs ? enqueueUnixMs - kStampSlackMs : 0;
    return savMtimeMs >= lo && savMtimeMs <= enqueueUnixMs + kStampWriteWindowMs;
}

enum class MetaVerdict : uint8_t
{
    StampMatch, // stamped, and the .sav is the stamped one
    WindowOk,   // enqueue-written, unstamped, .sav written inside the enqueue window
    LegacyOk,   // legacy envelope, .sav not newer than the meta file
    Unproven,   // nothing to compare (no .sav / unreadable / no file time): keep trust
    Stale,      // proven to belong to another version of the slot
};

struct SavFileId
{
    bool present = false;
    uint64_t size = 0;
    uint64_t mtime_ms = 0; // unix ms
};

// `metaFileMtimeMs` is the write time (unix ms) of the NolaMeta file, 0 when unknown; only legacy envelopes use it.
// `hashSav` returns the xxh64 of the .sav, or nullopt when it cannot be read. It only runs when size matches and the
// write times differ, so the common case needs no file read.
template <class HashFn>
inline MetaVerdict judge_meta(const EnvHeader &h, const SavFileId &sav, uint64_t metaFileMtimeMs, HashFn &&hashSav,
                              const char **whyOut = nullptr)
{
    const char *why = "";
    MetaVerdict v = MetaVerdict::Unproven;
    if (!sav.present)
        why = "no_sav";
    else if (h.stamped())
    {
        if (sav.size != h.sav_size)
        {
            v = MetaVerdict::Stale;
            why = "stamp_size";
        }
        else if (sav.mtime_ms == h.sav_mtime_ms)
        {
            v = MetaVerdict::StampMatch;
            why = "stamp_mtime";
        }
        else if (const std::optional<uint64_t> hh = hashSav(); !hh.has_value())
            why = "hash_unreadable";
        else if (*hh == h.sav_hash)
        {
            v = MetaVerdict::StampMatch;
            why = "stamp_hash";
        }
        else
        {
            v = MetaVerdict::Stale;
            why = "stamp_hash";
        }
    }
    else if (h.enq_seq == 0)
    {
        if (metaFileMtimeMs == 0)
            why = "no_meta_time";
        else if (sav.mtime_ms <= metaFileMtimeMs + kLegacySlackMs)
        {
            v = MetaVerdict::LegacyOk;
            why = "legacy_file_times";
        }
        else
        {
            v = MetaVerdict::Stale;
            why = "legacy_sav_after_meta";
        }
    }
    else
    {
        const uint64_t at = h.unix_ms;
        if (at == 0)
            why = "no_time";
        else if (sav_mtime_in_window(at, sav.mtime_ms))
        {
            v = MetaVerdict::WindowOk;
            why = "window";
        }
        else
        {
            v = MetaVerdict::Stale;
            why = sav.mtime_ms > at ? "sav_after_window" : "sav_before_meta";
        }
    }
    if (whyOut)
        *whyOut = why;
    return v;
}

// Ordering of NolaMeta file operations on one GUID. `enqSeq` names the save write, `ver` orders the writes of one
// enqueue. An operation is superseded when a newer enqueue exists or when it is not newer than what already landed.
inline bool write_superseded(uint64_t slotEnqSeq, uint64_t committedVer, uint64_t opEnqSeq, uint64_t opVer)
{
    return opEnqSeq < slotEnqSeq || opVer <= committedVer;
}

// True when operation A is newer than operation B.
inline bool write_newer(uint64_t aEnqSeq, uint64_t aVer, uint64_t bEnqSeq, uint64_t bVer)
{
    return aEnqSeq != bEnqSeq ? aEnqSeq > bEnqSeq : aVer > bVer;
}

struct MetaGcEntry
{
    std::string hguid;
    uint64_t mtime = 0;
};

// Pure store-aware GC selector for Host\NolaMeta\nola_<hguid>.sav.
// Safety rules:
// 1) Disabled when coopsaves == 0.
// 2) Only runs when active save store is coop_host (aborts on Main Menu SaveGames / coop_client).
// 3) Aborts if Data\*.sav set is empty (prevents catastrophic purge on unmounted/empty path).
// 4) Keeps all nola_<hguid>.sav matching an existing <hguid>.sav in Host Data\, plus up to keepOrphans newest orphans.
inline std::vector<std::string> select_nola_meta_gc_deletes(bool isHostStore, int64_t coopsavesFlag,
                                                            const std::unordered_set<std::string> &dataSavHguids,
                                                            const std::vector<MetaGcEntry> &metaEntries,
                                                            size_t keepOrphans = 5)
{
    std::vector<std::string> deletes;
    if (coopsavesFlag == 0 || !isHostStore || dataSavHguids.empty())
        return deletes;

    std::vector<MetaGcEntry> orphans;
    for (const MetaGcEntry &e : metaEntries)
    {
        if (dataSavHguids.count(e.hguid) == 0)
            orphans.push_back(e);
    }
    if (orphans.size() <= keepOrphans)
        return deletes;
    std::sort(orphans.begin(), orphans.end(), [](const MetaGcEntry &a, const MetaGcEntry &b) {
        if (a.mtime != b.mtime)
            return a.mtime > b.mtime;
        return a.hguid > b.hguid;
    });
    for (size_t i = keepOrphans; i < orphans.size(); ++i)
        deletes.push_back(orphans[i].hguid);
    return deletes;
}

// The NolaMeta directories owed a GC after one batch of writes: each distinct (root, store kind) once, in the
// order the batch first wrote to it. A batch can write to more than one root (the host switched slots between
// enqueues), and every one of them is owed its scan.
struct GcOwed
{
    struct Root
    {
        std::wstring path;
        bool isHostStore = false;
    };
    std::vector<Root> roots;

    void add(const std::wstring &path, bool isHostStore)
    {
        if (path.empty())
            return;
        for (const Root &r : roots)
            if (r.isHostStore == isHostStore && r.path == path)
                return;
        roots.push_back({path, isHostStore});
    }
};

// One-job-at-a-time gate for a thread-pool work object. Every SubmitThreadpoolWork of the same object may start
// its own callback on another pool thread, so submitting once per enqueue runs the drain loop on several threads
// at once. With the gate, only the request that finds the worker idle submits; the running worker keeps draining
// until its queues are empty, so a request made in the meantime is picked up by that loop instead.
// Every call is made under the mutex that guards the queues: `request()` after the producer pushed its item,
// `idle()` in the same critical section where the worker saw the queues empty (a request cannot slip in between),
// `reset()` when the pool object is created or torn down.
struct WorkGate
{
    bool scheduled = false;

    // True when the caller must submit a pool callback now.
    bool request()
    {
        if (scheduled)
            return false;
        scheduled = true;
        return true;
    }
    void idle()
    {
        scheduled = false;
    }
    void reset()
    {
        scheduled = false;
    }
};
} // namespace s2m_vault::meta
