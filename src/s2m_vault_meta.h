#pragma once
#include "nola_hash.h"
#include "nola_tlv.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <map>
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

inline constexpr uint16_t kWldSharedStash = 0x0001;
inline constexpr uint16_t kWldLootTaken = 0x0002;
inline constexpr uint16_t kWldArtTaken = 0x0003;
inline constexpr uint16_t kWldStashOps = 0x0004;
inline constexpr uint16_t kWldQuestLog = 0x0005;
inline constexpr uint16_t kWldRwLedger = 0x0006;
inline constexpr uint16_t kWldBlkLedger = 0x0007;
inline constexpr uint16_t kWldDobjBroken = 0x0008;
inline constexpr uint16_t kWldModKv = 0x0009;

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
    uint64_t unix_ms = 0;
    std::string pak_sig;
    std::string mod_manifest;
    std::string host_ckey;
};

struct EnvWorld
{
    std::string shared_stash;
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

inline std::vector<uint8_t> encode_envelope(const EnvEnvelope &env)
{
    ::nola::tlv::Writer top;

    {
        ::nola::tlv::Writer hw;
        if (!env.header.hguid.empty())
            hw.write_str(kHdrHguid, env.header.hguid);
        if (!env.header.cid.empty())
            hw.write_str(kHdrCid, env.header.cid);
        hw.write_i32(kHdrKh, env.header.kh);
        hw.write_u64(kHdrUnixMs, env.header.unix_ms);
        if (!env.header.pak_sig.empty())
            hw.write_str(kHdrPakSig, env.header.pak_sig);
        if (!env.header.mod_manifest.empty())
            hw.write_str(kHdrModManifest, env.header.mod_manifest);
        if (!env.header.host_ckey.empty())
            hw.write_str(kHdrHostCkey, env.header.host_ckey);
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
} // namespace s2m_vault::meta
