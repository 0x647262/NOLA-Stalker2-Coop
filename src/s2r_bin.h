#pragma once
// Dynamic binary quantized NPC wire codec (T_NPCB), session-scoped dynamic
// string interning (T_STR), per-recipient distance-tiered scheduling
// (<40 m / <80 m / <120 m / >=120 m), and wire priority lane splitting.
// Pure C++23 with zero UE4SS or Win32 dependencies.

#include "nola_strmap.h"
#include "nola_x1.h"
#include "nola_fnv.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace s2r::bin
{

constexpr uint8_t kProtoVer = 2;
constexpr uint8_t kTypeNpcB = 14;
constexpr uint8_t kTypeStr = 15;
constexpr uint8_t kBinVer = 1;
constexpr size_t kMtuSafe = 1150;

// Wire priority lanes
constexpr uint8_t kLaneP0 = 0; // Fast lane: T_HDR + T0 (<40 m) + gunfire + urgent events (<1150 B unfragmented)
constexpr uint8_t kLaneP1 = 1; // Medium lane: T1 (40-80 m) + T2 wake events + string defs
constexpr uint8_t kLaneP2 = 2; // Bulk lane: T2/T3 (>=80 m / settled corpses) + looks + cover + AppCache + SaveXfer

// Distance tier thresholds in cm (Unreal units)
constexpr double kTier0MaxCm = 4000.0;  // < 40 m  -> T0 (30 Hz, div 1, P0)
constexpr double kTier1MaxCm = 8000.0;  // < 80 m  -> T1 (15 Hz, div 2, P1)
constexpr double kTier2MaxCm = 12000.0; // < 120 m -> T2 (6 Hz,  div 5, P1/P2)
                                        // >= 120 m -> T3 (2 Hz, div 15; settled corpse 1 Hz, div 30, P2)

// NPC flag bit constants mirrored from s2n_nat.cpp
constexpr uint32_t kFlAlive = 1u << 0;
constexpr uint32_t kFlCrouch = 1u << 1;
constexpr uint32_t kFlAim = 1u << 2;
constexpr uint32_t kFlShoot = 1u << 3;
constexpr uint32_t kFlThreat = 1u << 4;
constexpr uint32_t kFlRun = 1u << 7;
constexpr uint32_t kFlMut = 1u << 10;
constexpr uint32_t kFlZombie = 1u << 14;
constexpr uint32_t kFlZombFake = 1u << 15;
constexpr uint32_t kFlTalkable = 1u << 20;
constexpr uint32_t kFlHidden = 1u << 23;
constexpr uint32_t kFlSeat = 1u << 29; // bit 30 is the NPC phantom flag, bit 31 free (24..28 used by s2nmab)

// T_STR flags
constexpr uint8_t kStrFlagDefs = 0x00;
constexpr uint8_t kStrFlagReq = 0x01;
constexpr uint8_t kStrFlagReset = 0x02;

// T_NPCB packet flags
constexpr uint8_t kPktHasRadius = 1u << 0;
constexpr uint8_t kPktIsPresence = 1u << 1;
constexpr uint8_t kPktLaneShift = 2;
constexpr uint8_t kPktLaneMask = 0x03u << kPktLaneShift;
constexpr uint8_t kPktHasExtra = 1u << 4;

// T_NPCB per-NPC field bitmask (uint16_t)
constexpr uint16_t kF_KeyPos = 1u << 0;   // int32_t x, y, zg (12 B)
constexpr uint16_t kF_DeltaPos = 1u << 1; // int16_t dx, dy, dz (6 B)
constexpr uint16_t kF_Vel = 1u << 2;      // int16_t vx, vy, vz (6 B)
constexpr uint16_t kF_Yaw = 1u << 3;      // uint16_t yaw_q (2 B)
constexpr uint16_t kF_FlHp = 1u << 4;     // uint32_t fl + uint16_t hp (6 B)
constexpr uint16_t kF_Ident = 1u << 5;    // pid + nm + lk + sid_id
constexpr uint16_t kF_Ext = 1u << 6;      // eq + ls + cb + bs + ws
constexpr uint16_t kF_Focus = 1u << 7;    // int32_t fx, fy, fz (12 B)
constexpr uint16_t kF_Qg = 1u << 8;       // 16-byte quest GUID
constexpr uint16_t kF_TierShift = 9;      // bits 9..10: distance tier 0..3
constexpr uint16_t kF_TierMask = 0x03u << kF_TierShift;
constexpr uint16_t kF_FullReset = 1u << 11; // full keyframe reset for this UID
constexpr uint16_t kF_ExtFlag = 1u << 12;   // NpcState::ext == true
constexpr uint16_t kF_Sleep = 1u << 13;     // #6: stationary sleeping NPC
constexpr uint16_t kF_Settled = 1u << 14;   // #8: settled corpse keepalive
constexpr uint16_t kF_Nsid = 1u << 15;      // interned native prototype SID (uint16_t)

// Extra section IDs inside T_NPCB
constexpr uint8_t kSecEnd = 0;
constexpr uint8_t kSecMontage = 1;
constexpr uint8_t kSecWeapon = 2;
constexpr uint8_t kSecBullet = 3;
constexpr uint8_t kSecCover = 4;
constexpr uint8_t kSecLook = 5;
constexpr uint8_t kSecNu = 6;
constexpr uint8_t kSecLost = 7;
constexpr uint8_t kSecHitReact = 8;

constexpr size_t kMaxExtraVecCap = 512;

// Client-side timeout helpers for tiered presence & kinematics (shared with s2n_nat.cpp)
inline double tier_lost_timeout(uint8_t tier, double base_natlost, bool sleeping = false, bool settled = false)
{
    double t = base_natlost > 0.0 ? base_natlost : 3.0;
    switch (tier)
    {
    case 0:
        break;
    case 1:
        t = (std::max)(t, 4.0);
        break;
    case 2:
        t = (std::max)(t, 6.0);
        break;
    default:
        t = (std::max)(t, 10.0);
        break;
    }
    if (settled)
        t = (std::max)(t, 18.0);
    else if (sleeping)
        t = (std::max)(t, 25.0);
    return t;
}

inline double tier_kin_timeout(uint8_t tier)
{
    switch (tier)
    {
    case 0:
        return 1.5;
    case 1:
        return 2.0;
    case 2:
        return 3.0;
    default:
        return 5.0;
    }
}

inline uint8_t distance_tier(double dist_cm)
{
    if (dist_cm < kTier0MaxCm)
        return 0;
    if (dist_cm < kTier1MaxCm)
        return 1;
    if (dist_cm < kTier2MaxCm)
        return 2;
    return 3;
}

inline uint32_t tier_cadence_div(uint8_t tier, bool settled_corpse)
{
    if (settled_corpse)
        return 30; // 1 Hz @ 30 Hz
    switch (tier)
    {
    case 0:
        return 1; // 30 Hz
    case 1:
        return 2; // 15 Hz
    case 2:
        return 5; // 6 Hz
    default:
        return 15; // 2 Hz
    }
}

inline int16_t clamp_i16(int32_t v)
{
    if (v > 32767)
        return 32767;
    if (v < -32767)
        return -32767;
    return static_cast<int16_t>(v);
}

inline bool fits_delta_i16(int32_t cur, int32_t base)
{
    int64_t d = static_cast<int64_t>(cur) - static_cast<int64_t>(base);
    return d >= -32767 && d <= 32767;
}

inline uint16_t quantize_yaw(double deg)
{
    double a = std::fmod(deg, 360.0);
    if (a < 0.0)
        a += 360.0;
    long long q = std::llround(a * (65536.0 / 360.0));
    return static_cast<uint16_t>(q & 0xFFFFll);
}

inline double dequantize_yaw(uint16_t q)
{
    return static_cast<double>(q) * (360.0 / 65536.0);
}

inline int dequantize_yaw_deg_i(uint16_t q)
{
    int d = static_cast<int>(std::lround(dequantize_yaw(q))) % 360;
    if (d < 0)
        d += 360;
    return d;
}

// Little-endian binary read/write helpers
struct BufW
{
    std::string &b;
    void u8(uint8_t v)
    {
        b.push_back(static_cast<char>(v));
    }
    void i8(int8_t v)
    {
        u8(static_cast<uint8_t>(v));
    }
    void u16(uint16_t v)
    {
        b.push_back(static_cast<char>(v & 0xFFu));
        b.push_back(static_cast<char>((v >> 8) & 0xFFu));
    }
    void i16(int16_t v)
    {
        u16(static_cast<uint16_t>(v));
    }
    void u32(uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
            b.push_back(static_cast<char>((v >> (i * 8)) & 0xFFu));
    }
    void i32(int32_t v)
    {
        u32(static_cast<uint32_t>(v));
    }
    void i64(int64_t v)
    {
        uint64_t u = static_cast<uint64_t>(v);
        for (int i = 0; i < 8; ++i)
            b.push_back(static_cast<char>((u >> (i * 8)) & 0xFFu));
    }
    void bytes(const void *p, size_t n)
    {
        if (n)
            b.append(static_cast<const char *>(p), n);
    }
};

struct BufR
{
    const uint8_t *p = nullptr;
    size_t n = 0;
    size_t pos = 0;
    BufR(std::string_view sv) : p(reinterpret_cast<const uint8_t *>(sv.data())), n(sv.size()), pos(0)
    {
    }
    size_t rem() const
    {
        return pos <= n ? n - pos : 0;
    }
    bool u8(uint8_t &v)
    {
        if (rem() < 1)
            return false;
        v = p[pos++];
        return true;
    }
    bool i8(int8_t &v)
    {
        uint8_t t = 0;
        if (!u8(t))
            return false;
        v = static_cast<int8_t>(t);
        return true;
    }
    bool u16(uint16_t &v)
    {
        if (rem() < 2)
            return false;
        v = static_cast<uint16_t>(p[pos]) | (static_cast<uint16_t>(p[pos + 1]) << 8);
        pos += 2;
        return true;
    }
    bool i16(int16_t &v)
    {
        uint16_t t = 0;
        if (!u16(t))
            return false;
        v = static_cast<int16_t>(t);
        return true;
    }
    bool u32(uint32_t &v)
    {
        if (rem() < 4)
            return false;
        v = static_cast<uint32_t>(p[pos]) | (static_cast<uint32_t>(p[pos + 1]) << 8) |
            (static_cast<uint32_t>(p[pos + 2]) << 16) | (static_cast<uint32_t>(p[pos + 3]) << 24);
        pos += 4;
        return true;
    }
    bool i32(int32_t &v)
    {
        uint32_t t = 0;
        if (!u32(t))
            return false;
        v = static_cast<int32_t>(t);
        return true;
    }
    bool i64(int64_t &v)
    {
        if (rem() < 8)
            return false;
        uint64_t u = 0;
        for (int i = 0; i < 8; ++i)
            u |= static_cast<uint64_t>(p[pos + i]) << (i * 8);
        pos += 8;
        v = static_cast<int64_t>(u);
        return true;
    }
    bool bytes(void *dst, size_t cnt)
    {
        if (rem() < cnt)
            return false;
        if (cnt)
            std::memcpy(dst, p + pos, cnt);
        pos += cnt;
        return true;
    }
    bool str_view(size_t cnt, std::string_view &out)
    {
        if (rem() < cnt)
            return false;
        out = std::string_view(reinterpret_cast<const char *>(p + pos), cnt);
        pos += cnt;
        return true;
    }
};

// Hex helpers for 16-byte Quest GUID and 160-byte cover state
inline int hex_nib(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

inline bool hex_to_bytes(std::string_view hex, uint8_t *out, size_t byte_len)
{
    if (hex.size() != byte_len * 2)
        return false;
    for (size_t i = 0; i < byte_len; ++i)
    {
        int hi = hex_nib(hex[i * 2]);
        int lo = hex_nib(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

inline std::string bytes_to_hex(const uint8_t *in, size_t byte_len, bool upper)
{
    static const char kUp[] = "0123456789ABCDEF";
    static const char kLo[] = "0123456789abcdef";
    const char *tab = upper ? kUp : kLo;
    std::string s;
    s.reserve(byte_len * 2);
    for (size_t i = 0; i < byte_len; ++i)
    {
        s.push_back(tab[(in[i] >> 4) & 0xFu]);
        s.push_back(tab[in[i] & 0xFu]);
    }
    return s;
}

// ============================================================================
// Dynamic Session-Scoped String Interning (T_STR = 15)
// ============================================================================

inline bool is_bin_pkt(std::string_view dg, uint8_t &typ_out)
{
    if (dg.size() < 5 || dg[0] != 'S' || dg[1] != '2' || static_cast<uint8_t>(dg[2]) != kProtoVer)
        return false;
    uint8_t t = static_cast<uint8_t>(dg[3]);
    if (t == kTypeNpcB || t == kTypeStr)
    {
        typ_out = t;
        return true;
    }
    return false;
}

inline bool is_str_request(std::string_view dg)
{
    if (dg.size() < 10 || dg[0] != 'S' || dg[1] != '2' || static_cast<uint8_t>(dg[2]) != kProtoVer ||
        static_cast<uint8_t>(dg[3]) != kTypeStr)
        return false;
    return (static_cast<uint8_t>(dg[5]) & kStrFlagReq) != 0;
}

inline uint8_t npcb_lane(std::string_view dg)
{
    if (dg.size() < 6 || static_cast<uint8_t>(dg[3]) != kTypeNpcB)
        return kLaneP1;
    return static_cast<uint8_t>((static_cast<uint8_t>(dg[5]) & kPktLaneMask) >> kPktLaneShift);
}

class StrInterner
{
  public:
    static constexpr uint16_t kMaxId = 65534;

    uint16_t epoch() const
    {
        return epoch_;
    }

    size_t size() const
    {
        return strs_.size();
    }

    void reset(uint16_t new_epoch = 0)
    {
        strs_.clear();
        str_to_id_.clear();
        if (new_epoch != 0)
            epoch_ = new_epoch;
        else
            epoch_ = (epoch_ == 65535) ? 1 : static_cast<uint16_t>(epoch_ + 1);
    }

    uint16_t intern(std::string_view s)
    {
        if (s.empty())
            return 0;
        if (s.size() > 65535)
            s = s.substr(0, 65535);
        if (auto it = str_to_id_.find(s); it != str_to_id_.end())
            return it->second;
        if (strs_.size() >= kMaxId)
            reset();
        strs_.emplace_back(s);
        const uint16_t id = static_cast<uint16_t>(strs_.size());
        str_to_id_.emplace(strs_.back(), id);
        return id;
    }

    // Ids are dense and assigned in order, so id N lives at strs_[N - 1]. The pointer is valid until the next
    // intern() or reset().
    const std::string *get(uint16_t id) const
    {
        if (id == 0 || id > strs_.size())
            return nullptr;
        return &strs_[id - 1];
    }

  private:
    uint16_t epoch_ = 1;
    std::vector<std::string> strs_;
    nola::StrMap<uint16_t> str_to_id_;
};

class StrPeerState
{
  public:
    static constexpr uint8_t kRedundantTx = 3;

    uint16_t epoch() const
    {
        return epoch_;
    }

    void reset(uint16_t epoch = 0)
    {
        epoch_ = epoch;
        slots_.clear();
        touched_.clear();
        need_reset_flag_ = true;
    }

    void sync_epoch(uint16_t epoch)
    {
        if (epoch_ != epoch)
            reset(epoch);
    }

    void note_used(uint16_t id, bool urgent)
    {
        if (id == 0)
            return;
        if (id < slots_.size() && slots_[id].sent >= kRedundantTx)
            return;
        mark(id, urgent ? kPendUrgent : kPendNormal);
    }

    // Parse client T_STR request packet and queue missing IDs for immediate resend
    bool on_request(std::string_view dg)
    {
        if (!is_str_request(dg))
            return false;
        BufR r(dg.substr(4));
        uint8_t ver = 0, fl = 0;
        uint16_t ep = 0, cnt = 0;
        if (!r.u8(ver) || ver != kBinVer || !r.u8(fl) || !r.u16(ep) || !r.u16(cnt))
            return false;
        if (cnt > 256)
            return false;
        for (uint16_t i = 0; i < cnt; ++i)
        {
            uint16_t id = 0;
            if (!r.u16(id))
                return false;
            if (id != 0)
                mark(id, kPendResend);
        }
        return true;
    }

    void flush_defs(const StrInterner &tab, std::vector<std::string> &out_p0, std::vector<std::string> &out_p1,
                    size_t max_dg = kMtuSafe)
    {
        sync_epoch(tab.epoch());
        // An id queued on both lanes is defined on both; a requested resend skips the redundancy cap.
        std::vector<uint16_t> p0_ids, p1_ids;
        for (uint16_t id : touched_)
        {
            Slot &s = slots_[id];
            if ((s.pend & kPendResend) != 0 || ((s.pend & kPendUrgent) != 0 && s.sent < kRedundantTx))
                p0_ids.push_back(id);
            if ((s.pend & kPendNormal) != 0 && s.sent < kRedundantTx)
                p1_ids.push_back(id);
            s.pend = 0;
        }
        touched_.clear();

        auto pack_list = [&](std::vector<uint16_t> &ids, std::vector<std::string> &out) {
            if (ids.empty())
                return;
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            size_t idx = 0;
            while (idx < ids.size())
            {
                std::string dg;
                dg.reserve((std::min)(max_dg, size_t{1200}));
                dg.append("S2", 2);
                dg.push_back(static_cast<char>(kProtoVer));
                dg.push_back(static_cast<char>(kTypeStr));
                BufW w(dg);
                w.u8(kBinVer);
                uint8_t fl = kStrFlagDefs;
                if (need_reset_flag_)
                {
                    fl |= kStrFlagReset;
                    need_reset_flag_ = false;
                }
                w.u8(fl);
                w.u16(epoch_);
                size_t cnt_pos = dg.size();
                w.u16(0); // placeholder for count
                uint16_t packed = 0;
                while (idx < ids.size())
                {
                    uint16_t id = ids[idx];
                    const std::string *sv = tab.get(id);
                    if (!sv)
                    {
                        ++idx;
                        continue;
                    }
                    size_t need = 4 + sv->size();
                    if (packed > 0 && dg.size() + need > max_dg)
                        break;
                    w.u16(id);
                    w.u16(static_cast<uint16_t>(sv->size()));
                    w.bytes(sv->data(), sv->size());
                    ++packed;
                    Slot &s = slot(id);
                    if (s.sent < kRedundantTx)
                        ++s.sent;
                    ++idx;
                }
                if (packed > 0)
                {
                    dg[cnt_pos] = static_cast<char>(packed & 0xFFu);
                    dg[cnt_pos + 1] = static_cast<char>((packed >> 8) & 0xFFu);
                    out.push_back(std::move(dg));
                }
            }
        };
        pack_list(p0_ids, out_p0);
        pack_list(p1_ids, out_p1);
    }

  private:
    static constexpr uint8_t kPendUrgent = 1;
    static constexpr uint8_t kPendNormal = 2;
    static constexpr uint8_t kPendResend = 4;

    // Per-id state indexed by id: how often it was sent and which queues it waits in.
    struct Slot
    {
        uint8_t sent = 0;
        uint8_t pend = 0;
    };

    Slot &slot(uint16_t id)
    {
        if (id >= slots_.size())
            slots_.resize(static_cast<size_t>(id) + 1);
        return slots_[id];
    }

    // Queues an id once however often it is marked; touched_ lists every id with pending bits.
    void mark(uint16_t id, uint8_t bit)
    {
        Slot &s = slot(id);
        if (s.pend == 0)
            touched_.push_back(id);
        s.pend = static_cast<uint8_t>(s.pend | bit);
    }

    uint16_t epoch_ = 0;
    bool need_reset_flag_ = true;
    std::vector<Slot> slots_;
    std::vector<uint16_t> touched_;
};

class StrTable
{
  public:
    uint16_t epoch() const
    {
        return epoch_;
    }
    size_t size() const
    {
        return by_id_.size();
    }
    bool has_missing() const
    {
        return !missing_.empty();
    }
    size_t missing_count() const
    {
        return missing_.size();
    }

    void reset(uint16_t new_epoch = 0)
    {
        epoch_ = new_epoch;
        by_id_.clear();
        missing_.clear();
    }

    void ensure_epoch(uint16_t ep)
    {
        if (ep != 0 && epoch_ != 0 && ep != epoch_)
            reset(ep);
        else if (epoch_ == 0 && ep != 0)
            epoch_ = ep;
    }

    bool feed_defs(std::string_view dg)
    {
        if (dg.size() < 10 || dg[0] != 'S' || dg[1] != '2' || static_cast<uint8_t>(dg[2]) != kProtoVer ||
            static_cast<uint8_t>(dg[3]) != kTypeStr)
            return false;
        BufR r(dg.substr(4));
        uint8_t ver = 0, fl = 0;
        uint16_t ep = 0, cnt = 0;
        if (!r.u8(ver) || ver != kBinVer || !r.u8(fl) || !r.u16(ep) || !r.u16(cnt))
            return false;
        if ((fl & kStrFlagReq) != 0)
            return true;
        if ((fl & kStrFlagReset) != 0 && ep != epoch_)
            reset(ep);
        else
            ensure_epoch(ep);
        for (uint16_t i = 0; i < cnt; ++i)
        {
            uint16_t id = 0, len = 0;
            std::string_view sv;
            if (!r.u16(id) || !r.u16(len) || !r.str_view(len, sv))
                return false;
            if (id != 0)
            {
                by_id_[id].assign(sv);
                missing_.erase(id);
            }
        }
        return true;
    }

    const std::string *lookup(uint16_t id)
    {
        if (id == 0)
        {
            static const std::string kEmpty;
            return &kEmpty;
        }
        auto it = by_id_.find(id);
        if (it != by_id_.end())
            return &it->second;
        missing_.insert(id);
        return nullptr;
    }

    const std::string *peek(uint16_t id) const
    {
        if (id == 0)
        {
            static const std::string kEmpty;
            return &kEmpty;
        }
        auto it = by_id_.find(id);
        return it == by_id_.end() ? nullptr : &it->second;
    }

    bool build_req(std::string &out_dg) const
    {
        if (missing_.empty())
            return false;
        out_dg.clear();
        out_dg.append("S2", 2);
        out_dg.push_back(static_cast<char>(kProtoVer));
        out_dg.push_back(static_cast<char>(kTypeStr));
        BufW w(out_dg);
        w.u8(kBinVer);
        w.u8(kStrFlagReq);
        w.u16(epoch_);
        uint16_t cnt = static_cast<uint16_t>((std::min)(missing_.size(), size_t{64}));
        w.u16(cnt);
        uint16_t n = 0;
        for (uint16_t id : missing_)
        {
            if (n >= cnt)
                break;
            w.u16(id);
            ++n;
        }
        return true;
    }

  private:
    uint16_t epoch_ = 0;
    std::unordered_map<uint16_t, std::string> by_id_;
    std::unordered_set<uint16_t> missing_;
};

// ============================================================================
// Structured NPC Snapshot Types (100% lossless representation of #NN: and #NL:)
// ============================================================================

struct NpcState
{
    int32_t uid = 0;
    int32_t pid = 0;
    std::string nm;
    int32_t x = 0, y = 0, zg = 0;
    uint16_t yaw_q = 0;
    int16_t vx = 0, vy = 0, vz = 0;
    uint32_t fl = 0;
    uint16_t hp = 0;
    uint32_t lk = 0;
    bool ext = false;
    int8_t eq = -1;
    uint8_t ls = 0;
    uint32_t cb = 0;
    int32_t bs = 0, ws = 0;
    int32_t fx = 0, fy = 0, fz = 0;
    std::string sid;
    std::string nsid;
    bool has_qg = false;
    std::array<uint8_t, 16> qg{};
    uint8_t tier = 0;
    uint8_t view_mask = 0xFFu;
    bool sleeping = false;
    bool settled = false;
    int64_t last_host_ms = 0;
};

struct MontageRec
{
    int32_t uid = 0;
    uint8_t kind = 0; // 0='b', 1='w', 2='o'
    int32_t seq = 0;
    int32_t pos_ms = 0;
    int16_t rate_milli = 0;
    bool has_rate = false;
    bool is_retransmit = false;
    bool loop_hold = false;
    std::vector<int8_t> nx;
    std::string path;
    uint16_t path_id = 0;
};

struct HitReactRec
{
    int32_t uid = 0;
    uint16_t seq = 0;
    uint8_t part = 0;
    int16_t dir_cdeg = 0;
    int16_t v_cdeg = 0;
};

struct WeaponRec
{
    int32_t uid = 0;
    std::string sid; // empty == "-"
    uint16_t sid_id = 0;
};

struct BulletRec
{
    int32_t uid = 0;
    int32_t seq = 0;
    uint16_t age_ms = 0;
    int32_t sx = 0, sy = 0, sz = 0;
    int16_t f = 0;
    uint8_t n = 0;
    std::array<int32_t, 36> d{};
};

struct CoverRec
{
    int32_t uid = 0;
    int16_t pp = 0, pv = 0;
    std::array<uint8_t, 160> raw{};
};

struct LookRec
{
    int32_t uid = 0;
    std::string look;
    uint16_t look_id = 0;
};

struct NuRec
{
    int32_t uid = 0;
    bool has_qg = false;
    uint8_t view_mask = 0xFFu;
    std::array<uint8_t, 16> qg{};
};

struct NpcSnapshot
{
    int64_t host_ms = 0;
    bool has_radius = false;
    double host_r = 0.0;
    int hp_scale = 100;
    uint32_t join_wake_epoch = 0;
    std::vector<NpcState> npcs;
    std::vector<MontageRec> montages;
    std::vector<WeaponRec> weapons;
    std::vector<BulletRec> bullets;
    std::vector<CoverRec> covers;
    std::vector<LookRec> looks;
    std::vector<NuRec> nu;
    std::vector<int32_t> lost_uids;
    std::vector<HitReactRec> hits;
};

// Mirrors the host's look records into the cache and drops the look of every UID the host reports despawned, so a
// UID reused by a new NPC never re-seeds the previous occupant's look.
inline void update_look_cache(std::unordered_map<int32_t, std::string> &cache, const NpcSnapshot &snap)
{
    for (int32_t uid : snap.lost_uids)
        cache.erase(uid);
    for (const LookRec &lr : snap.looks)
        cache[lr.uid] = lr.look;
}

// ============================================================================
// #NN: and #NL: Extractor / Parser / Renderer
// ============================================================================

// Extracts #NN:... and #NL:... from x1, returning x1 with those tags stripped. A payload runs to the next header, so
// a '#' that starts no header stays in it.
inline bool extract_nn_nl(std::string_view x1, std::string &stripped_x1, std::string &nn_payload,
                          std::string &nl_payload)
{
    nn_payload.clear();
    nl_payload.clear();
    bool found = false;
    stripped_x1.clear();
    size_t keep_from = 0;
    for (const nola::x1::Frame &f : nola::x1::frames(x1, nola::x1::End::next_header))
    {
        if (f.tag != "NN" && f.tag != "NL")
            continue;
        if (!found)
        {
            found = true;
            stripped_x1.reserve(x1.size());
        }
        stripped_x1.append(x1.substr(keep_from, f.begin - keep_from));
        keep_from = f.end;
        (f.tag == "NN" ? nn_payload : nl_payload).assign(f.payload);
    }
    if (!found)
        stripped_x1.assign(x1);
    else
        stripped_x1.append(x1.substr(keep_from));
    return found;
}

inline bool parse_i32_sv(std::string_view sv, int32_t &out)
{
    if (sv.empty())
        return false;
    char buf[32];
    if (sv.size() >= sizeof(buf))
        return false;
    std::memcpy(buf, sv.data(), sv.size());
    buf[sv.size()] = '\0';
    char *end = nullptr;
    long long v = std::strtoll(buf, &end, 10);
    if (end != buf + sv.size())
        return false;
    out = static_cast<int32_t>(v);
    return true;
}

inline bool parse_u32_sv(std::string_view sv, uint32_t &out, int base = 10)
{
    if (sv.empty())
        return false;
    char buf[32];
    if (sv.size() >= sizeof(buf))
        return false;
    std::memcpy(buf, sv.data(), sv.size());
    buf[sv.size()] = '\0';
    char *end = nullptr;
    unsigned long long v = std::strtoull(buf, &end, base);
    if (end != buf + sv.size())
        return false;
    out = static_cast<uint32_t>(v);
    return true;
}

inline bool parse_i64_sv(std::string_view sv, int64_t &out)
{
    if (sv.empty())
        return false;
    char buf[40];
    if (sv.size() >= sizeof(buf))
        return false;
    std::memcpy(buf, sv.data(), sv.size());
    buf[sv.size()] = '\0';
    char *end = nullptr;
    long long v = std::strtoll(buf, &end, 10);
    if (end != buf + sv.size())
        return false;
    out = static_cast<int64_t>(v);
    return true;
}

inline void parse_nn_nl(std::string_view nn, std::string_view nl, NpcSnapshot &out)
{
    out = NpcSnapshot{};
    size_t i = 0;
    while (i < nn.size())
    {
        size_t j = nn.find(';', i);
        if (j == std::string_view::npos)
            j = nn.size();
        std::string_view e = nn.substr(i, j - i);
        i = j + 1;
        if (e.empty())
            continue;
        char c0 = e[0];
        if (c0 == 't')
        {
            int64_t ms = 0;
            if (parse_i64_sv(e.substr(1), ms) && ms > 0)
                out.host_ms = ms;
            continue;
        }
        if (c0 == 'r')
        {
            std::string tmp(e.substr(1));
            double r = std::atof(tmp.c_str());
            if (r > 0.0)
            {
                out.host_r = r;
                out.has_radius = true;
            }
            continue;
        }
        if (c0 == 'h' && e.size() == 2 && e[1] >= '1' && e[1] <= '6')
        {
            int s = 1;
            for (int k = 0; k < e[1] - '0'; ++k)
                s *= 10;
            out.hp_scale = s;
            continue;
        }
        if (c0 == 'l')
        {
            size_t q = 1;
            while (q < e.size())
            {
                size_t cm = e.find(',', q);
                if (cm == std::string_view::npos)
                    cm = e.size();
                std::string_view tok = e.substr(q, cm - q);
                size_t sl = tok.find('/');
                int32_t u = 0;
                if (parse_i32_sv(sl == std::string_view::npos ? tok : tok.substr(0, sl), u) && u != 0)
                    out.lost_uids.push_back(u);
                q = cm + 1;
            }
            continue;
        }
        if (c0 == 'u')
        {
            size_t q = 1;
            while (q < e.size())
            {
                size_t cm = e.find(',', q);
                if (cm == std::string_view::npos)
                    cm = e.size();
                std::string_view tok = e.substr(q, cm - q);
                size_t sl = tok.find('/');
                int32_t u = 0;
                if (parse_i32_sv(sl == std::string_view::npos ? tok : tok.substr(0, sl), u) && u != 0)
                {
                    NuRec nr;
                    nr.uid = u;
                    if (sl != std::string_view::npos)
                    {
                        std::string_view gsv = tok.substr(sl + 1);
                        if (hex_to_bytes(gsv, nr.qg.data(), 16))
                            nr.has_qg = true;
                    }
                    out.nu.push_back(nr);
                }
                q = cm + 1;
            }
            continue;
        }
        if (c0 == 'n')
        {
            size_t cm = e.find(',');
            if (cm != std::string_view::npos && cm >= 2)
            {
                int32_t u = 0;
                if (parse_i32_sv(e.substr(1, cm - 1), u) && u != 0)
                {
                    std::string_view nsv = e.substr(cm + 1);
                    for (auto &nr : out.npcs)
                    {
                        if (nr.uid == u)
                        {
                            nr.nsid.assign(nsv);
                            break;
                        }
                    }
                }
            }
            continue;
        }
        if (c0 == 'w')
        {
            size_t cm = e.find(',');
            if (cm != std::string_view::npos && cm >= 2)
            {
                int32_t u = 0;
                if (parse_i32_sv(e.substr(1, cm - 1), u) && u != 0)
                {
                    std::string_view sv = e.substr(cm + 1);
                    WeaponRec wr;
                    wr.uid = u;
                    if (sv != "-")
                        wr.sid.assign(sv);
                    out.weapons.push_back(std::move(wr));
                }
            }
            continue;
        }
        if (c0 == 'v')
        {
            size_t c1 = e.find(',');
            if (c1 != std::string_view::npos && c1 >= 2)
            {
                int32_t u = 0;
                if (parse_i32_sv(e.substr(1, c1 - 1), u) && e.size() > c1 + 1 + 320)
                {
                    CoverRec cr;
                    cr.uid = u;
                    if (hex_to_bytes(e.substr(c1 + 1, 320), cr.raw.data(), 160))
                    {
                        std::string_view rest = e.substr(c1 + 1 + 320);
                        if (!rest.empty() && rest[0] == ',')
                        {
                            rest.remove_prefix(1);
                            size_t c2 = rest.find(',');
                            int32_t pp = 0, pv = 0;
                            if (c2 != std::string_view::npos && parse_i32_sv(rest.substr(0, c2), pp) &&
                                parse_i32_sv(rest.substr(c2 + 1), pv))
                            {
                                cr.pp = clamp_i16(pp);
                                cr.pv = clamp_i16(pv);
                                out.covers.push_back(cr);
                            }
                        }
                    }
                }
            }
            continue;
        }
        if (c0 == 'm')
        {
            // m<uid>,<b|w|o>,<seq>,<pos_ms>,[r<rate>,][x<nx>,]<path>
            size_t p = 1;
            auto next_tok = [&](std::string_view &tok) -> bool {
                if (p > e.size())
                    return false;
                size_t cm = e.find(',', p);
                if (cm == std::string_view::npos)
                {
                    tok = e.substr(p);
                    p = e.size() + 1;
                }
                else
                {
                    tok = e.substr(p, cm - p);
                    p = cm + 1;
                }
                return true;
            };
            std::string_view tu, tk, ts, tp;
            if (next_tok(tu) && next_tok(tk) && next_tok(ts) && next_tok(tp) && tk.size() == 1 &&
                (tk[0] == 'b' || tk[0] == 'w' || tk[0] == 'o'))
            {
                MontageRec mr;
                mr.kind = tk[0] == 'w' ? 1 : tk[0] == 'o' ? 2 : 0;
                if (parse_i32_sv(tu, mr.uid) && parse_i32_sv(ts, mr.seq) && parse_i32_sv(tp, mr.pos_ms))
                {
                    while (p < e.size() && (e[p] == 'r' || e[p] == 'x' || e[p] == 'h'))
                    {
                        size_t cm = e.find(',', p);
                        if (cm == std::string_view::npos)
                            break;
                        std::string_view opt = e.substr(p, cm - p);
                        if (opt[0] == 'r')
                        {
                            int32_t rv = 0;
                            if (parse_i32_sv(opt.substr(1), rv))
                            {
                                mr.rate_milli = clamp_i16(rv);
                                mr.has_rate = true;
                            }
                        }
                        else if (opt[0] == 'h')
                        {
                            if (opt == "h1")
                                mr.loop_hold = true;
                            else
                                break;
                        }
                        else if (opt[0] == 'x')
                        {
                            size_t q = 1;
                            while (q < opt.size())
                            {
                                size_t dt = opt.find('.', q);
                                if (dt == std::string_view::npos)
                                    dt = opt.size();
                                int32_t nv = 0;
                                if (parse_i32_sv(opt.substr(q, dt - q), nv))
                                    mr.nx.push_back(static_cast<int8_t>(std::clamp(nv, -128, 127)));
                                q = dt + 1;
                            }
                        }
                        p = cm + 1;
                    }
                    if (p < e.size())
                    {
                        mr.path.assign(e.substr(p));
                        out.montages.push_back(std::move(mr));
                    }
                }
            }
            continue;
        }
        if (c0 == 'j')
        {
            // j<uid>,<seq>,<part>,<dir_cdeg>,<v_cdeg>
            int32_t vals[5]{};
            int k = 0;
            size_t p = 1;
            while (p < e.size() && k < 5)
            {
                size_t cm = e.find(',', p);
                if (cm == std::string_view::npos)
                    cm = e.size();
                if (!parse_i32_sv(e.substr(p, cm - p), vals[k]))
                {
                    k = -1;
                    break;
                }
                ++k;
                p = cm + 1;
            }
            if (k == 5 && vals[0] != 0 && vals[1] > 0 && vals[1] <= 65535 && vals[2] >= 0 && vals[2] <= 255)
            {
                HitReactRec hr;
                hr.uid = vals[0];
                hr.seq = static_cast<uint16_t>(vals[1]);
                hr.part = static_cast<uint8_t>(vals[2]);
                hr.dir_cdeg = clamp_i16(vals[3]);
                hr.v_cdeg = clamp_i16(vals[4]);
                out.hits.push_back(hr);
            }
            continue;
        }
        if (c0 == 'b')
        {
            int32_t vals[8 + 36];
            int k = 0;
            size_t p = 1;
            while (p < e.size() && k < 8 + 36)
            {
                size_t cm = e.find(',', p);
                if (cm == std::string_view::npos)
                    cm = e.size();
                if (!parse_i32_sv(e.substr(p, cm - p), vals[k]))
                {
                    k = -1;
                    break;
                }
                ++k;
                p = cm + 1;
            }
            if (k >= 8 && vals[7] >= 1 && vals[7] <= 12 && k == 8 + 3 * vals[7])
            {
                BulletRec br;
                br.uid = vals[0];
                br.seq = vals[1];
                br.age_ms = static_cast<uint16_t>(std::clamp(vals[2], 0, 65535));
                br.sx = vals[3];
                br.sy = vals[4];
                br.sz = vals[5];
                br.f = clamp_i16(vals[6]);
                br.n = static_cast<uint8_t>(vals[7]);
                for (int q = 0; q < 3 * vals[7]; ++q)
                    br.d[(size_t)q] = vals[8 + q];
                out.bullets.push_back(br);
            }
            continue;
        }
        // NPC row: 12, 20, 21, or 22 comma-separated fields
        std::string_view f[24];
        int nf = 0;
        size_t p = 0;
        while (p <= e.size() && nf < 24)
        {
            size_t cm = e.find(',', p);
            if (cm == std::string_view::npos)
            {
                f[nf++] = e.substr(p);
                break;
            }
            f[nf++] = e.substr(p, cm - p);
            p = cm + 1;
        }
        if (nf != 12 && nf != 20 && nf != 21 && nf != 22)
            continue;
        NpcState s;
        int32_t yaw_i = 0, vx_i = 0, vy_i = 0, hp_i = 0;
        if (!parse_i32_sv(f[0], s.uid) || s.uid == 0 || !parse_i32_sv(f[1], s.pid) || !parse_i32_sv(f[3], s.x) ||
            !parse_i32_sv(f[4], s.y) || !parse_i32_sv(f[5], s.zg) || !parse_i32_sv(f[6], yaw_i) ||
            !parse_i32_sv(f[7], vx_i) || !parse_i32_sv(f[8], vy_i) || !parse_u32_sv(f[9], s.fl, 10) ||
            !parse_i32_sv(f[10], hp_i) || !parse_u32_sv(f[11], s.lk, 16))
            continue;
        s.nm.assign(f[2]);
        s.yaw_q = quantize_yaw(static_cast<double>(yaw_i));
        s.vx = clamp_i16(vx_i);
        s.vy = clamp_i16(vy_i);
        s.vz = 0;
        s.hp = static_cast<uint16_t>(std::clamp(hp_i, 0, 65535));
        if (nf >= 20)
        {
            int32_t eq_i = -1, ls_i = 0, cb_i = 0;
            if (!parse_i32_sv(f[12], eq_i) || !parse_i32_sv(f[13], ls_i) || !parse_i32_sv(f[14], cb_i) ||
                !parse_i32_sv(f[15], s.bs) || !parse_i32_sv(f[16], s.ws) || !parse_i32_sv(f[17], s.fx) ||
                !parse_i32_sv(f[18], s.fy) || !parse_i32_sv(f[19], s.fz))
                continue;
            s.ext = true;
            s.eq = static_cast<int8_t>(std::clamp(eq_i, -128, 127));
            s.ls = static_cast<uint8_t>(std::clamp(ls_i, 0, 255));
            s.cb = static_cast<uint32_t>(cb_i);
        }
        if (nf >= 21 && f[20] != "-")
            s.sid.assign(f[20]);
        if (nf >= 22 && hex_to_bytes(f[21], s.qg.data(), 16))
            s.has_qg = true;
        out.npcs.push_back(std::move(s));
    }

    // Parse #NL: uid=look;uid2=look2
    size_t li = 0;
    while (li < nl.size())
    {
        size_t lj = nl.find(';', li);
        if (lj == std::string_view::npos)
            lj = nl.size();
        std::string_view tok = nl.substr(li, lj - li);
        li = lj + 1;
        size_t eq = tok.find('=');
        if (eq == std::string_view::npos)
            continue;
        int32_t u = 0;
        if (parse_i32_sv(tok.substr(0, eq), u))
        {
            LookRec lr;
            lr.uid = u;
            lr.look.assign(tok.substr(eq + 1));
            out.looks.push_back(std::move(lr));
        }
    }
}

// ============================================================================
// Binary Record Encode/Decode Helpers
// ============================================================================

inline bool is_u32_digits(std::string_view s, uint32_t &out)
{
    if (s.empty() || s.size() > 10)
        return false;
    uint64_t v = 0;
    for (char c : s)
    {
        if (c < '0' || c > '9')
            return false;
        v = v * 10u + static_cast<uint64_t>(c - '0');
        if (v > 0xFFFFFFFFull)
            return false;
    }
    if (s.size() > 1 && s[0] == '0')
        return false;
    out = static_cast<uint32_t>(v);
    return true;
}

inline uint64_t fnv1a_bytes(const void *data, size_t len, uint64_t seed = nola::fnv::kBasis)
{
    return nola::fnv::hash_bytes(data, len, seed);
}

inline std::string serialize_snapshot(const NpcSnapshot &snap)
{
    std::string out;
    out.reserve(64 + snap.npcs.size() * 88 + snap.covers.size() * 170 + snap.looks.size() * 48);
    out.append("S2NS", 4);
    BufW w(out);
    w.u8(1); // version
    w.i64(snap.host_ms);
    w.u8(snap.has_radius ? 1 : 0);
    uint64_t hr_bits = 0;
    std::memcpy(&hr_bits, &snap.host_r, sizeof(hr_bits));
    w.i64(static_cast<int64_t>(hr_bits));
    w.i32(static_cast<int32_t>(snap.hp_scale));
    w.u32(snap.join_wake_epoch);

    const uint16_t n_npcs = static_cast<uint16_t>((std::min)(snap.npcs.size(), size_t{65535}));
    w.u16(n_npcs);
    for (uint16_t i = 0; i < n_npcs; ++i)
    {
        const NpcState &n = snap.npcs[i];
        w.i32(n.uid);
        w.i32(n.pid);
        const uint16_t nml = static_cast<uint16_t>((std::min)(n.nm.size(), size_t{65535}));
        w.u16(nml);
        w.bytes(n.nm.data(), nml);
        w.i32(n.x);
        w.i32(n.y);
        w.i32(n.zg);
        w.u16(n.yaw_q);
        w.i16(n.vx);
        w.i16(n.vy);
        w.i16(n.vz);
        w.u32(n.fl);
        w.u16(n.hp);
        w.u32(n.lk);
        const uint8_t nf = static_cast<uint8_t>((n.ext ? 1u : 0u) | (n.has_qg ? 2u : 0u) | (!n.nsid.empty() ? 4u : 0u));
        w.u8(nf);
        w.u8(n.view_mask);
        if (n.ext)
        {
            w.i8(n.eq);
            w.u8(n.ls);
            w.u32(n.cb);
            w.i32(n.bs);
            w.i32(n.ws);
            w.i32(n.fx);
            w.i32(n.fy);
            w.i32(n.fz);
            const uint16_t sl = static_cast<uint16_t>((std::min)(n.sid.size(), size_t{65535}));
            w.u16(sl);
            w.bytes(n.sid.data(), sl);
        }
        if (n.has_qg)
            w.bytes(n.qg.data(), 16);
        if (!n.nsid.empty())
        {
            const uint16_t nsl = static_cast<uint16_t>((std::min)(n.nsid.size(), size_t{65535}));
            w.u16(nsl);
            w.bytes(n.nsid.data(), nsl);
        }
    }

    const uint16_t n_mon = static_cast<uint16_t>((std::min)(snap.montages.size(), size_t{65535}));
    w.u16(n_mon);
    for (uint16_t i = 0; i < n_mon; ++i)
    {
        const MontageRec &m = snap.montages[i];
        w.i32(m.uid);
        const uint8_t kf = static_cast<uint8_t>((m.kind & 3u) | (m.has_rate ? 0x80u : 0u) |
                                                (m.is_retransmit ? 0x40u : 0u) | (m.loop_hold ? 0x20u : 0u));
        w.u8(kf);
        w.i32(m.seq);
        w.i32(m.pos_ms);
        w.i16(m.rate_milli);
        const uint16_t pl = static_cast<uint16_t>((std::min)(m.path.size(), size_t{65535}));
        w.u16(pl);
        w.bytes(m.path.data(), pl);
        const uint8_t nxc = static_cast<uint8_t>((std::min)(m.nx.size(), size_t{32}));
        w.u8(nxc);
        for (uint8_t q = 0; q < nxc; ++q)
            w.i8(m.nx[q]);
    }

    const uint16_t n_wpn = static_cast<uint16_t>((std::min)(snap.weapons.size(), size_t{65535}));
    w.u16(n_wpn);
    for (uint16_t i = 0; i < n_wpn; ++i)
    {
        const WeaponRec &wr = snap.weapons[i];
        w.i32(wr.uid);
        const uint16_t sl = static_cast<uint16_t>((std::min)(wr.sid.size(), size_t{65535}));
        w.u16(sl);
        w.bytes(wr.sid.data(), sl);
    }

    const uint16_t n_bul = static_cast<uint16_t>((std::min)(snap.bullets.size(), size_t{65535}));
    w.u16(n_bul);
    for (uint16_t i = 0; i < n_bul; ++i)
    {
        const BulletRec &b = snap.bullets[i];
        w.i32(b.uid);
        w.i32(b.seq);
        w.u16(b.age_ms);
        w.i32(b.sx);
        w.i32(b.sy);
        w.i32(b.sz);
        w.i16(b.f);
        const uint8_t bn = static_cast<uint8_t>((std::min<uint8_t>)(b.n, 12));
        w.u8(bn);
        for (int q = 0; q < 3 * bn; ++q)
            w.i32(b.d[(size_t)q]);
    }

    const uint16_t n_cov = static_cast<uint16_t>((std::min)(snap.covers.size(), size_t{65535}));
    w.u16(n_cov);
    for (uint16_t i = 0; i < n_cov; ++i)
    {
        const CoverRec &c = snap.covers[i];
        w.i32(c.uid);
        w.i16(c.pp);
        w.i16(c.pv);
        w.bytes(c.raw.data(), 160);
    }

    const uint16_t n_lk = static_cast<uint16_t>((std::min)(snap.looks.size(), size_t{65535}));
    w.u16(n_lk);
    for (uint16_t i = 0; i < n_lk; ++i)
    {
        const LookRec &l = snap.looks[i];
        w.i32(l.uid);
        const uint16_t ll = static_cast<uint16_t>((std::min)(l.look.size(), size_t{65535}));
        w.u16(ll);
        w.bytes(l.look.data(), ll);
    }

    const uint16_t n_nu = static_cast<uint16_t>((std::min)(snap.nu.size(), size_t{65535}));
    w.u16(n_nu);
    for (uint16_t i = 0; i < n_nu; ++i)
    {
        const NuRec &nr = snap.nu[i];
        w.i32(nr.uid);
        w.u8(nr.view_mask);
        w.u8(nr.has_qg ? 1 : 0);
        if (nr.has_qg)
            w.bytes(nr.qg.data(), 16);
    }

    const uint16_t n_lost = static_cast<uint16_t>((std::min)(snap.lost_uids.size(), size_t{65535}));
    w.u16(n_lost);
    for (uint16_t i = 0; i < n_lost; ++i)
        w.i32(snap.lost_uids[i]);

    const uint16_t n_hits = static_cast<uint16_t>((std::min)(snap.hits.size(), kMaxExtraVecCap));
    w.u16(n_hits);
    for (uint16_t i = 0; i < n_hits; ++i)
    {
        const HitReactRec &hr = snap.hits[i];
        w.i32(hr.uid);
        w.u16(hr.seq);
        w.u8(hr.part);
        w.i16(hr.dir_cdeg);
        w.i16(hr.v_cdeg);
    }

    return out;
}

inline bool deserialize_snapshot(std::string_view blob, NpcSnapshot &out)
{
    out = NpcSnapshot{};
    if (blob.size() < 5 || blob.compare(0, 4, "S2NS") != 0)
        return false;
    BufR r(blob.substr(4));
    uint8_t ver = 0, hr_fl = 0;
    int64_t hr_bits = 0;
    int32_t hp_s = 100;
    if (!r.u8(ver) || ver != 1 || !r.i64(out.host_ms) || !r.u8(hr_fl) || !r.i64(hr_bits) || !r.i32(hp_s) ||
        !r.u32(out.join_wake_epoch))
        return false;
    out.has_radius = (hr_fl & 1u) != 0;
    uint64_t hr_u = static_cast<uint64_t>(hr_bits);
    std::memcpy(&out.host_r, &hr_u, sizeof(out.host_r));
    out.hp_scale = hp_s;

    // A count is only trusted when the bytes left can hold that many records of the smallest possible size, so a
    // hostile blob cannot make the vectors below allocate more than the blob itself could describe.
    const auto fits = [&r](size_t n, size_t min_rec) { return n <= r.rem() / min_rec; };

    uint16_t n_npcs = 0;
    if (!r.u16(n_npcs) || !fits(n_npcs, 42))
        return false;
    out.npcs.resize(n_npcs);
    for (uint16_t i = 0; i < n_npcs; ++i)
    {
        NpcState &n = out.npcs[i];
        uint16_t nml = 0;
        std::string_view nmsv;
        uint8_t nf = 0;
        if (!r.i32(n.uid) || !r.i32(n.pid) || !r.u16(nml) || !r.str_view(nml, nmsv) || !r.i32(n.x) || !r.i32(n.y) ||
            !r.i32(n.zg) || !r.u16(n.yaw_q) || !r.i16(n.vx) || !r.i16(n.vy) || !r.i16(n.vz) || !r.u32(n.fl) ||
            !r.u16(n.hp) || !r.u32(n.lk) || !r.u8(nf) || !r.u8(n.view_mask))
            return false;
        n.nm.assign(nmsv);
        n.ext = (nf & 1u) != 0;
        n.has_qg = (nf & 2u) != 0;
        const bool has_nsid = (nf & 4u) != 0;
        if (n.ext)
        {
            uint16_t sl = 0;
            std::string_view ssv;
            if (!r.i8(n.eq) || !r.u8(n.ls) || !r.u32(n.cb) || !r.i32(n.bs) || !r.i32(n.ws) || !r.i32(n.fx) ||
                !r.i32(n.fy) || !r.i32(n.fz) || !r.u16(sl) || !r.str_view(sl, ssv))
                return false;
            n.sid.assign(ssv);
        }
        if (n.has_qg && !r.bytes(n.qg.data(), 16))
            return false;
        if (has_nsid)
        {
            uint16_t nsl = 0;
            std::string_view nsv;
            if (!r.u16(nsl) || !r.str_view(nsl, nsv))
                return false;
            n.nsid.assign(nsv);
        }
    }

    uint16_t n_mon = 0;
    if (!r.u16(n_mon) || !fits(n_mon, 18))
        return false;
    out.montages.resize(n_mon);
    for (uint16_t i = 0; i < n_mon; ++i)
    {
        MontageRec &m = out.montages[i];
        uint8_t kf = 0, nxc = 0;
        uint16_t pl = 0;
        std::string_view psv;
        if (!r.i32(m.uid) || !r.u8(kf) || !r.i32(m.seq) || !r.i32(m.pos_ms) || !r.i16(m.rate_milli) || !r.u16(pl) ||
            !r.str_view(pl, psv) || !r.u8(nxc) || nxc > 32)
            return false;
        m.kind = kf & 3u;
        m.has_rate = (kf & 0x80u) != 0;
        m.is_retransmit = (kf & 0x40u) != 0;
        m.loop_hold = (kf & 0x20u) != 0;
        m.path.assign(psv);
        m.nx.resize(nxc);
        for (uint8_t q = 0; q < nxc; ++q)
            if (!r.i8(m.nx[q]))
                return false;
    }

    uint16_t n_wpn = 0;
    if (!r.u16(n_wpn) || !fits(n_wpn, 6))
        return false;
    out.weapons.resize(n_wpn);
    for (uint16_t i = 0; i < n_wpn; ++i)
    {
        WeaponRec &wr = out.weapons[i];
        uint16_t sl = 0;
        std::string_view ssv;
        if (!r.i32(wr.uid) || !r.u16(sl) || !r.str_view(sl, ssv))
            return false;
        wr.sid.assign(ssv);
    }

    uint16_t n_bul = 0;
    if (!r.u16(n_bul) || !fits(n_bul, 25))
        return false;
    out.bullets.resize(n_bul);
    for (uint16_t i = 0; i < n_bul; ++i)
    {
        BulletRec &b = out.bullets[i];
        if (!r.i32(b.uid) || !r.i32(b.seq) || !r.u16(b.age_ms) || !r.i32(b.sx) || !r.i32(b.sy) || !r.i32(b.sz) ||
            !r.i16(b.f) || !r.u8(b.n) || b.n > 12)
            return false;
        for (int q = 0; q < 3 * b.n; ++q)
            if (!r.i32(b.d[(size_t)q]))
                return false;
    }

    uint16_t n_cov = 0;
    if (!r.u16(n_cov) || !fits(n_cov, 168))
        return false;
    out.covers.resize(n_cov);
    for (uint16_t i = 0; i < n_cov; ++i)
    {
        CoverRec &c = out.covers[i];
        if (!r.i32(c.uid) || !r.i16(c.pp) || !r.i16(c.pv) || !r.bytes(c.raw.data(), 160))
            return false;
    }

    uint16_t n_lk = 0;
    if (!r.u16(n_lk) || !fits(n_lk, 6))
        return false;
    out.looks.resize(n_lk);
    for (uint16_t i = 0; i < n_lk; ++i)
    {
        LookRec &l = out.looks[i];
        uint16_t ll = 0;
        std::string_view lsv;
        if (!r.i32(l.uid) || !r.u16(ll) || !r.str_view(ll, lsv))
            return false;
        l.look.assign(lsv);
    }

    uint16_t n_nu = 0;
    if (!r.u16(n_nu) || !fits(n_nu, 6))
        return false;
    out.nu.resize(n_nu);
    for (uint16_t i = 0; i < n_nu; ++i)
    {
        NuRec &nr = out.nu[i];
        uint8_t hq = 0;
        if (!r.i32(nr.uid) || !r.u8(nr.view_mask) || !r.u8(hq))
            return false;
        nr.has_qg = (hq != 0);
        if (nr.has_qg && !r.bytes(nr.qg.data(), 16))
            return false;
    }

    uint16_t n_lost = 0;
    if (!r.u16(n_lost) || !fits(n_lost, 4))
        return false;
    out.lost_uids.resize(n_lost);
    for (uint16_t i = 0; i < n_lost; ++i)
        if (!r.i32(out.lost_uids[i]))
            return false;

    if (r.rem() > 0)
    {
        uint16_t n_hits = 0;
        if (!r.u16(n_hits) || n_hits > kMaxExtraVecCap || !fits(n_hits, 11))
            return false;
        out.hits.resize(n_hits);
        for (uint16_t i = 0; i < n_hits; ++i)
        {
            HitReactRec &hr = out.hits[i];
            if (!r.i32(hr.uid) || !r.u16(hr.seq) || !r.u8(hr.part) || !r.i16(hr.dir_cdeg) || !r.i16(hr.v_cdeg))
                return false;
        }
    }

    return true;
}

// Per-recipient pose bits that go on the wire in place of the NpcState's own sleeping/settled fields.
struct PoseBits
{
    bool sleeping = false;
    bool settled = false;
};

inline void encode_npc_record_preinterned(const NpcState &cur, const NpcState *base, bool force_key, uint8_t tier,
                                          PoseBits pose, uint16_t sid_id, bool nm_is_num, uint32_t nm_num,
                                          uint16_t nm_str_id, std::string &out, uint16_t nsid_id = 0)
{
    bool key = force_key || !base || !fits_delta_i16(cur.x, base->x) || !fits_delta_i16(cur.y, base->y) ||
               !fits_delta_i16(cur.zg, base->zg);

    uint16_t mask = static_cast<uint16_t>((tier & 3u) << kF_TierShift);
    if (cur.ext)
        mask |= kF_ExtFlag;
    if (pose.sleeping)
        mask |= kF_Sleep;
    if (pose.settled)
        mask |= kF_Settled;

    if (key)
    {
        mask |= kF_FullReset | kF_KeyPos | kF_Yaw | kF_FlHp | kF_Ident;
        if (cur.vx != 0 || cur.vy != 0 || cur.vz != 0)
            mask |= kF_Vel;
        if (cur.ext)
            mask |= kF_Ext;
        if (cur.fx != 0 || cur.fy != 0 || cur.fz != 0)
            mask |= kF_Focus;
        if (cur.has_qg)
            mask |= kF_Qg;
        if (nsid_id != 0)
            mask |= kF_Nsid;
    }
    else
    {
        if (cur.x != base->x || cur.y != base->y || cur.zg != base->zg)
            mask |= kF_DeltaPos;
        if (cur.vx != base->vx || cur.vy != base->vy || cur.vz != base->vz)
            mask |= kF_Vel;
        if (cur.yaw_q != base->yaw_q)
            mask |= kF_Yaw;
        if (cur.fl != base->fl || cur.hp != base->hp)
            mask |= kF_FlHp;
        if (cur.pid != base->pid || cur.nm != base->nm || cur.lk != base->lk || cur.sid != base->sid)
            mask |= kF_Ident;
        if (cur.ext && (!base->ext || cur.eq != base->eq || cur.ls != base->ls || cur.cb != base->cb ||
                        cur.bs != base->bs || cur.ws != base->ws))
            mask |= kF_Ext;
        if (cur.fx != base->fx || cur.fy != base->fy || cur.fz != base->fz)
            mask |= kF_Focus;
        if (cur.has_qg != base->has_qg || (cur.has_qg && cur.qg != base->qg))
            mask |= kF_Qg;
        if (cur.nsid != base->nsid)
            mask |= kF_Nsid;
    }

    BufW w(out);
    w.u32(static_cast<uint32_t>(cur.uid));
    w.u16(mask);

    if (mask & kF_KeyPos)
    {
        w.i32(cur.x);
        w.i32(cur.y);
        w.i32(cur.zg);
    }
    else if (mask & kF_DeltaPos)
    {
        w.i16(static_cast<int16_t>(cur.x - base->x));
        w.i16(static_cast<int16_t>(cur.y - base->y));
        w.i16(static_cast<int16_t>(cur.zg - base->zg));
    }

    if (mask & kF_Vel)
    {
        w.i16(cur.vx);
        w.i16(cur.vy);
        w.i16(cur.vz);
    }
    if (mask & kF_Yaw)
    {
        w.u16(cur.yaw_q);
    }
    if (mask & kF_FlHp)
    {
        w.u32(cur.fl);
        w.u16(cur.hp);
    }
    if (mask & kF_Ident)
    {
        w.i32(cur.pid);
        if (cur.nm.empty())
        {
            w.u8(0);
        }
        else if (nm_is_num)
        {
            w.u8(1);
            w.u32(nm_num);
        }
        else
        {
            w.u8(2);
            w.u16(nm_str_id);
        }
        w.u32(cur.lk);
        w.u16(sid_id);
    }
    if (mask & kF_Ext)
    {
        w.i8(cur.eq);
        w.u8(cur.ls);
        w.u32(cur.cb);
        w.i32(cur.bs);
        w.i32(cur.ws);
    }
    if (mask & kF_Focus)
    {
        w.i32(cur.fx);
        w.i32(cur.fy);
        w.i32(cur.fz);
    }
    if (mask & kF_Qg)
    {
        w.u8(cur.has_qg ? 1 : 0);
        if (cur.has_qg)
            w.bytes(cur.qg.data(), 16);
    }
    if (mask & kF_Nsid)
    {
        w.u16(nsid_id);
    }
}

inline void encode_npc_record(const NpcState &cur, const NpcState *base, bool force_key, uint8_t tier,
                              StrInterner &interner, StrPeerState &peer_str, bool urgent_str, std::string &out)
{
    uint16_t sid_id = interner.intern(cur.sid);
    if (sid_id != 0)
        peer_str.note_used(sid_id, urgent_str);

    uint16_t nsid_id = interner.intern(cur.nsid);
    if (nsid_id != 0 && (force_key || !base || cur.nsid != base->nsid))
        peer_str.note_used(nsid_id, urgent_str);

    uint32_t nm_num = 0;
    uint16_t nm_str_id = 0;
    bool nm_is_num = is_u32_digits(cur.nm, nm_num);
    if (!nm_is_num && !cur.nm.empty())
    {
        nm_str_id = interner.intern(cur.nm);
        peer_str.note_used(nm_str_id, urgent_str);
    }
    encode_npc_record_preinterned(cur, base, force_key, tier, {cur.sleeping, cur.settled}, sid_id, nm_is_num, nm_num,
                                  nm_str_id, out, nsid_id);
}

inline void encode_settled_keepalive(int32_t uid, uint8_t tier, bool ext, std::string &out)
{
    uint16_t mask = static_cast<uint16_t>(((tier & 3u) << kF_TierShift) | kF_Settled | (ext ? kF_ExtFlag : 0u));
    BufW w(out);
    w.u32(static_cast<uint32_t>(uid));
    w.u16(mask);
}

struct DecodedNpcMeta
{
    int32_t uid = 0;
    bool full_reset = false;
    bool has_ident = false;
    bool has_nsid = false;
    bool presence_only = false;
    bool ok = false;
    uint16_t pending_sid_id = 0;
    uint16_t pending_nm_id = 0;
    uint16_t pending_nsid_id = 0;
};

inline bool decode_npc_record(BufR &r, StrTable &str_tab, std::unordered_map<int32_t, NpcState> &baselines,
                              NpcState &out_state, DecodedNpcMeta &meta, int64_t pkt_host_ms = 0,
                              const std::unordered_map<int32_t, int64_t> *despawn_host_ms = nullptr)
{
    meta = DecodedNpcMeta{};
    uint32_t uid_u = 0;
    uint16_t mask = 0;
    if (!r.u32(uid_u) || !r.u16(mask))
        return false;
    int32_t uid = static_cast<int32_t>(uid_u);
    meta.uid = uid;
    meta.full_reset = (mask & kF_FullReset) != 0;
    meta.has_ident = (mask & kF_Ident) != 0;
    constexpr uint16_t kPayloadFieldsMask =
        kF_KeyPos | kF_DeltaPos | kF_Vel | kF_Yaw | kF_FlHp | kF_Ident | kF_Ext | kF_Focus | kF_Qg | kF_Nsid;
    if (!meta.full_reset && (mask & kF_Settled) != 0 && (mask & kPayloadFieldsMask) == 0)
        meta.presence_only = true;

    auto bit = baselines.find(uid);
    NpcState st;
    bool have_base = (bit != baselines.end());
    bool skip_apply = (uid == 0);
    if (!skip_apply && have_base && pkt_host_ms > 0 && bit->second.last_host_ms > 0 &&
        pkt_host_ms < bit->second.last_host_ms)
        skip_apply = true;
    if (!skip_apply && despawn_host_ms && pkt_host_ms > 0)
    {
        auto dit = despawn_host_ms->find(uid);
        if (dit != despawn_host_ms->end() && pkt_host_ms <= dit->second)
            skip_apply = true;
    }

    if (meta.full_reset)
    {
        st.uid = uid;
        if (have_base)
        {
            // Keep previously resolved strings as fallback if T_STR is in flight
            st.sid = bit->second.sid;
            st.nm = bit->second.nm;
            st.nsid = bit->second.nsid;
        }
    }
    else if (have_base)
    {
        st = bit->second;
    }
    else
    {
        st.uid = uid;
    }

    st.tier = static_cast<uint8_t>((mask & kF_TierMask) >> kF_TierShift);
    st.ext = (mask & kF_ExtFlag) != 0;
    st.sleeping = (mask & kF_Sleep) != 0;
    st.settled = (mask & kF_Settled) != 0;

    if (mask & kF_KeyPos)
    {
        if (!r.i32(st.x) || !r.i32(st.y) || !r.i32(st.zg))
            return false;
    }
    else if (mask & kF_DeltaPos)
    {
        int16_t dx = 0, dy = 0, dz = 0;
        if (!r.i16(dx) || !r.i16(dy) || !r.i16(dz))
            return false;
        st.x += dx;
        st.y += dy;
        st.zg += dz;
    }

    if (mask & kF_Vel)
    {
        if (!r.i16(st.vx) || !r.i16(st.vy) || !r.i16(st.vz))
            return false;
    }
    else if (meta.full_reset)
    {
        st.vx = st.vy = st.vz = 0;
    }

    if (mask & kF_Yaw)
    {
        if (!r.u16(st.yaw_q))
            return false;
    }

    if (mask & kF_FlHp)
    {
        if (!r.u32(st.fl) || !r.u16(st.hp))
            return false;
    }

    if (mask & kF_Ident)
    {
        uint8_t nm_mode = 0;
        if (!r.i32(st.pid) || !r.u8(nm_mode))
            return false;
        if (nm_mode == 0)
        {
            st.nm.clear();
        }
        else if (nm_mode == 1)
        {
            uint32_t num = 0;
            if (!r.u32(num))
                return false;
            st.nm = std::to_string(num);
        }
        else if (nm_mode == 2)
        {
            uint16_t nm_id = 0;
            if (!r.u16(nm_id))
                return false;
            const std::string *sv = skip_apply ? str_tab.peek(nm_id) : str_tab.lookup(nm_id);
            if (sv)
                st.nm = *sv;
            else if (!skip_apply)
                meta.pending_nm_id = nm_id;
        }
        else
            return false;

        uint16_t sid_id = 0;
        if (!r.u32(st.lk) || !r.u16(sid_id))
            return false;
        if (sid_id == 0)
        {
            st.sid.clear();
        }
        else
        {
            const std::string *sv = skip_apply ? str_tab.peek(sid_id) : str_tab.lookup(sid_id);
            if (sv)
                st.sid = *sv;
            else if (!skip_apply)
                meta.pending_sid_id = sid_id;
        }
    }

    if (mask & kF_Ext)
    {
        if (!r.i8(st.eq) || !r.u8(st.ls) || !r.u32(st.cb) || !r.i32(st.bs) || !r.i32(st.ws))
            return false;
    }
    else if (meta.full_reset && !st.ext)
    {
        st.eq = -1;
        st.ls = 0;
        st.cb = 0;
        st.bs = 0;
        st.ws = 0;
    }

    if (mask & kF_Focus)
    {
        if (!r.i32(st.fx) || !r.i32(st.fy) || !r.i32(st.fz))
            return false;
    }
    else if (meta.full_reset)
    {
        st.fx = st.fy = st.fz = 0;
    }

    if (mask & kF_Qg)
    {
        uint8_t hq = 0;
        if (!r.u8(hq))
            return false;
        st.has_qg = (hq != 0);
        if (st.has_qg)
        {
            if (!r.bytes(st.qg.data(), 16))
                return false;
        }
        else
            st.qg.fill(0);
    }
    else if (meta.full_reset)
    {
        st.has_qg = false;
        st.qg.fill(0);
    }

    if (mask & kF_Nsid)
    {
        uint16_t nsid_id = 0;
        if (!r.u16(nsid_id))
            return false;
        meta.has_nsid = true;
        if (nsid_id == 0)
        {
            st.nsid.clear();
        }
        else
        {
            const std::string *sv = skip_apply ? str_tab.peek(nsid_id) : str_tab.lookup(nsid_id);
            if (sv)
                st.nsid = *sv;
            else if (!skip_apply)
                meta.pending_nsid_id = nsid_id;
        }
    }
    else if (meta.full_reset)
    {
        st.nsid.clear();
    }

    if (skip_apply || (!meta.full_reset && !have_base))
    {
        // Stale cross-lane record, invalid uid == 0, or orphan delta without baseline:
        // binary reader has cleanly advanced; skip modifying baselines_.
        meta.ok = false;
        return true;
    }

    if (pkt_host_ms > 0)
        st.last_host_ms = pkt_host_ms;
    else if (have_base)
        st.last_host_ms = bit->second.last_host_ms;

    baselines[uid] = st;
    out_state = std::move(st);
    meta.ok = true;
    return true;
}

// ============================================================================
// Encode-Once Shared Snapshot Cache & Per-Recipient Slice-memcpy (Item #5A)
// ============================================================================

struct SharedNpcRec
{
    NpcState st;
    uint16_t sid_id = 0;
    uint16_t nsid_id = 0;
    uint16_t nm_str_id = 0;
    uint32_t nm_num = 0;
    bool nm_is_num = false;
    std::string key_rec; // Pre-encoded full keyframe record (tier=0, sleep=0, settled=0)
    bool has_bullet = false;
    bool has_fresh_montage = false;
    bool has_weapon = false;
    bool has_look = false;
    int32_t cover_idx = -1;
    uint64_t cov_hash = 0;
};

struct SharedExtraBlob
{
    int32_t uid = 0;
    uint16_t str_id = 0;
    bool is_retransmit = false;
    std::string blob;
};

struct SharedSnapCache
{
    int64_t host_ms = 0;
    bool has_radius = false;
    double host_r = 0.0;
    int hp_scale = 100;
    uint32_t join_wake_epoch = 0;
    uint16_t str_epoch = 0;
    std::vector<SharedNpcRec> npcs;
    std::vector<SharedExtraBlob> bullets;
    std::vector<SharedExtraBlob> montages;
    std::vector<SharedExtraBlob> weapons;
    std::vector<SharedExtraBlob> covers;
    std::vector<SharedExtraBlob> looks;
    std::vector<SharedExtraBlob> hits;
    std::vector<NuRec> nu;
    std::vector<int32_t> lost_uids;
    std::string lost_blob;
    const std::unordered_map<int32_t, std::string> *look_cache = nullptr;
};

inline void prepare_shared_snap(const NpcSnapshot &snap, StrInterner &interner, SharedSnapCache &out,
                                const std::unordered_map<int32_t, std::string> *look_cache = nullptr)
{
    out.host_ms = snap.host_ms;
    out.has_radius = snap.has_radius;
    out.host_r = snap.host_r;
    out.hp_scale = snap.hp_scale;
    out.join_wake_epoch = snap.join_wake_epoch;
    out.look_cache = look_cache;
    out.npcs.clear();
    out.bullets.clear();
    out.montages.clear();
    out.weapons.clear();
    out.covers.clear();
    out.looks.clear();
    out.hits.clear();
    out.nu = snap.nu;
    out.lost_uids = snap.lost_uids;
    out.lost_blob.clear();

    // Pre-check string interner headroom BEFORE encoding any records so one tick never mixes epochs.
    const size_t headroom = snap.npcs.size() * 5 + snap.montages.size() + snap.weapons.size() + snap.looks.size() + 64;
    if (interner.size() + headroom >= StrInterner::kMaxId)
        interner.reset();
    out.str_epoch = interner.epoch();

    std::unordered_set<int32_t> bullet_uids, fresh_mon_uids, wpn_uids, look_uids;
    bullet_uids.reserve(snap.bullets.size() + 4);
    for (const auto &b : snap.bullets)
        bullet_uids.insert(b.uid);
    for (const auto &m : snap.montages)
        if (!m.is_retransmit)
            fresh_mon_uids.insert(m.uid);
    for (const auto &w : snap.weapons)
        wpn_uids.insert(w.uid);
    for (const auto &l : snap.looks)
        look_uids.insert(l.uid);

    // Pre-encode covers ONCE per tick and index by uid
    std::unordered_map<int32_t, std::pair<int32_t, uint64_t>> cov_by_uid;
    out.covers.reserve(snap.covers.size());
    for (const auto &cr : snap.covers)
    {
        SharedExtraBlob eb;
        eb.uid = cr.uid;
        eb.blob.reserve(170);
        BufW w(eb.blob);
        w.u8(kSecCover);
        w.i32(cr.uid);
        w.i16(cr.pp);
        w.i16(cr.pv);
        w.bytes(cr.raw.data(), 160);
        uint64_t ch = fnv1a_bytes(cr.raw.data(), 160);
        ch = fnv1a_bytes(&cr.pp, sizeof(cr.pp), ch);
        ch = fnv1a_bytes(&cr.pv, sizeof(cr.pv), ch);
        cov_by_uid[cr.uid] = {static_cast<int32_t>(out.covers.size()), ch};
        out.covers.push_back(std::move(eb));
    }

    // Pre-intern & pre-encode NPC keyframe slices ONCE per tick
    out.npcs.reserve(snap.npcs.size());
    for (const NpcState &n : snap.npcs)
    {
        if (n.uid == 0)
            continue;
        SharedNpcRec rec;
        rec.st = n;
        rec.st.sleeping = false;
        rec.st.settled = false;
        rec.sid_id = interner.intern(n.sid);
        rec.nsid_id = interner.intern(n.nsid);
        rec.nm_is_num = is_u32_digits(n.nm, rec.nm_num);
        if (!rec.nm_is_num && !n.nm.empty())
            rec.nm_str_id = interner.intern(n.nm);
        rec.key_rec.reserve(72);
        encode_npc_record_preinterned(rec.st, nullptr, true, 0, {rec.st.sleeping, rec.st.settled}, rec.sid_id,
                                      rec.nm_is_num, rec.nm_num, rec.nm_str_id, rec.key_rec, rec.nsid_id);
        // Restore host settled flag on srec.st so encode_shared() can detect settled corpses per recipient,
        // while keeping rec.key_rec free of stale kF_Sleep/kF_Settled bits.
        rec.st.settled = n.settled;
        rec.has_bullet = bullet_uids.count(n.uid) > 0;
        rec.has_fresh_montage = fresh_mon_uids.count(n.uid) > 0;
        rec.has_weapon = wpn_uids.count(n.uid) > 0;
        rec.has_look = look_uids.count(n.uid) > 0;
        auto cit = cov_by_uid.find(n.uid);
        if (cit != cov_by_uid.end())
        {
            rec.cover_idx = cit->second.first;
            rec.cov_hash = cit->second.second;
        }
        out.npcs.push_back(std::move(rec));
    }

    // Pre-encode Bullets ONCE
    out.bullets.reserve(snap.bullets.size());
    for (const auto &b : snap.bullets)
    {
        SharedExtraBlob eb;
        eb.uid = b.uid;
        eb.blob.reserve(48 + 12 * b.n);
        BufW w(eb.blob);
        w.u8(kSecBullet);
        w.i32(b.uid);
        w.i32(b.seq);
        w.u16(b.age_ms);
        w.i32(b.sx);
        w.i32(b.sy);
        w.i32(b.sz);
        w.i16(b.f);
        w.u8(b.n);
        for (int q = 0; q < 3 * b.n; ++q)
            w.i32(b.d[(size_t)q]);
        out.bullets.push_back(std::move(eb));
    }

    // Pre-encode Montages ONCE
    out.montages.reserve(snap.montages.size());
    for (const auto &m : snap.montages)
    {
        SharedExtraBlob eb;
        eb.uid = m.uid;
        eb.str_id = interner.intern(m.path);
        eb.is_retransmit = m.is_retransmit;
        eb.blob.reserve(24 + m.nx.size());
        BufW w(eb.blob);
        w.u8(kSecMontage);
        w.i32(m.uid);
        w.u8(static_cast<uint8_t>((m.kind & 3u) | (m.has_rate ? 0x80u : 0u) | (m.loop_hold ? 0x20u : 0u)));
        w.i32(m.seq);
        w.i32(m.pos_ms);
        w.i16(m.rate_milli);
        w.u16(eb.str_id);
        uint8_t nxc = static_cast<uint8_t>((std::min)(m.nx.size(), size_t{32}));
        w.u8(nxc);
        for (uint8_t q = 0; q < nxc; ++q)
            w.i8(m.nx[q]);
        out.montages.push_back(std::move(eb));
    }

    // Pre-encode Weapons ONCE
    out.weapons.reserve(snap.weapons.size());
    for (const auto &wr : snap.weapons)
    {
        SharedExtraBlob eb;
        eb.uid = wr.uid;
        eb.str_id = interner.intern(wr.sid);
        eb.blob.reserve(8);
        BufW w(eb.blob);
        w.u8(kSecWeapon);
        w.i32(wr.uid);
        w.u16(eb.str_id);
        out.weapons.push_back(std::move(eb));
    }

    // Pre-encode Looks ONCE
    out.looks.reserve(snap.looks.size());
    for (const auto &lr : snap.looks)
    {
        SharedExtraBlob eb;
        eb.uid = lr.uid;
        eb.str_id = interner.intern(lr.look);
        eb.blob.reserve(8);
        BufW w(eb.blob);
        w.u8(kSecLook);
        w.i32(lr.uid);
        w.u16(eb.str_id);
        out.looks.push_back(std::move(eb));
    }

    // Pre-encode Lost ONCE
    if (!snap.lost_uids.empty())
    {
        out.lost_blob.reserve(4 + snap.lost_uids.size() * 4);
        BufW w(out.lost_blob);
        w.u8(kSecLost);
        uint16_t cnt = static_cast<uint16_t>((std::min)(snap.lost_uids.size(), size_t{256}));
        w.u16(cnt);
        for (uint16_t q = 0; q < cnt; ++q)
            w.i32(snap.lost_uids[q]);
    }

    // Pre-encode HitReactions ONCE (12 B each on wire)
    out.hits.reserve(snap.hits.size());
    for (const auto &hr : snap.hits)
    {
        if (hr.uid == 0 || hr.seq == 0)
            continue;
        SharedExtraBlob eb;
        eb.uid = hr.uid;
        eb.blob.reserve(12);
        BufW w(eb.blob);
        w.u8(kSecHitReact);
        w.i32(hr.uid);
        w.u16(hr.seq);
        w.u8(hr.part);
        w.i16(hr.dir_cdeg);
        w.i16(hr.v_cdeg);
        out.hits.push_back(std::move(eb));
    }
}

// ============================================================================
// Per-Recipient Distance-Tiered Binary Encoder (Host side)
// ============================================================================

class RecipientEncoder
{
  public:
    double keyframe_period_s = 2.0;
    double presence_period_s = 1.0;
    double corpse_settle_s = 3.0; // #8: |v| < 2 cm/s for > 3 s -> pulse 3x -> 0.2 Hz keepalive

    struct Stats
    {
        uint64_t ticks = 0;
        uint64_t npcs_key = 0;
        uint64_t npcs_delta = 0;
        uint64_t npcs_skipped = 0;
        uint64_t npcs_sleep_skip = 0;
        uint64_t npcs_settled_skip = 0;
        uint64_t wakes = 0;
        uint64_t despawns = 0;
        uint64_t p0_dgs = 0, p1_dgs = 0, p2_dgs = 0;
        uint64_t p0_bytes = 0, p1_bytes = 0, p2_bytes = 0;
    };

    Stats stats;
    StrPeerState str_peer;

    void reset(uint16_t str_epoch = 0)
    {
        tick_ = 0;
        // Keep lane_seq_ monotonically increasing across toggles/resets so peers never drop fresh T_NPCB.
        last_pres_at_ = -1e9;
        sent_.clear();
        active_uids_.clear();
        settled_uids_.clear();
        despawn_tx_.clear();
        str_peer.reset(str_epoch);
    }

    static uint16_t yaw_diff_steps(uint16_t a, uint16_t b)
    {
        uint16_t d = static_cast<uint16_t>(a - b);
        return d > 32768u ? static_cast<uint16_t>(65536u - d) : d;
    }

    // Check dirty state against last sent baseline (#6)
    static bool is_living_dirty(const NpcState &cur, const NpcState &prev, bool has_bullet, bool has_fresh_montage,
                                bool has_weapon, bool has_look, bool cov_changed)
    {
        if (std::abs(cur.x - prev.x) >= 1 || std::abs(cur.y - prev.y) >= 1 || std::abs(cur.zg - prev.zg) >= 1)
            return true;
        if (yaw_diff_steps(cur.yaw_q, prev.yaw_q) >= 182u) // >= ~1 deg
            return true;
        if (cur.fl != prev.fl || cur.hp != prev.hp || cur.lk != prev.lk)
            return true;
        if (cur.ext != prev.ext || cur.eq != prev.eq || cur.ls != prev.ls || cur.cb != prev.cb || cur.bs != prev.bs ||
            cur.ws != prev.ws)
            return true;
        if (cur.fx != prev.fx || cur.fy != prev.fy || cur.fz != prev.fz)
            return true;
        if (cur.pid != prev.pid || cur.nm != prev.nm || cur.sid != prev.sid || cur.nsid != prev.nsid ||
            cur.has_qg != prev.has_qg || (cur.has_qg && cur.qg != prev.qg))
            return true;
        if (has_bullet || has_fresh_montage || has_weapon || has_look || cov_changed)
            return true;
        const int spd2_cur = static_cast<int>(cur.vx) * cur.vx + static_cast<int>(cur.vy) * cur.vy;
        const int spd2_prev = static_cast<int>(prev.vx) * prev.vx + static_cast<int>(prev.vy) * prev.vy;
        if (std::abs(cur.vx - prev.vx) >= 5 || std::abs(cur.vy - prev.vy) >= 5 || (spd2_cur == 0 && spd2_prev >= 25))
            return true;
        return false;
    }

    // Immediate wake check for T1 / T2 / T3 against recipient's last-sent state
    static bool needs_wake(uint8_t tier, const NpcState &cur, const NpcState &prev, bool has_bullet, bool &promote_p0)
    {
        promote_p0 = false;
        const bool alive_chg = ((cur.fl ^ prev.fl) & kFlAlive) != 0;
        const bool zfake_chg = ((cur.fl ^ prev.fl) & kFlZombFake) != 0;
        const bool gunfire = has_bullet || (!(prev.fl & kFlShoot) && (cur.fl & kFlShoot));

        if (tier == 0)
            return true;

        if (tier == 1)
        {
            if (gunfire)
            {
                promote_p0 = true;
                return true;
            }
            if (alive_chg || zfake_chg)
                return true;
            if (cur.hp != prev.hp)
                return true;
            if (((cur.cb >> 8) & 0xFFu) != ((prev.cb >> 8) & 0xFFu))
                return true; // hit counter
            if (cur.eq != prev.eq || cur.ls != prev.ls)
                return true;
            constexpr uint32_t kStateFl = kFlCrouch | kFlAim | kFlThreat | kFlRun | kFlHidden | kFlSeat;
            if (((cur.fl ^ prev.fl) & kStateFl) != 0)
                return true;
            if (((cur.cb ^ prev.cb) & 0x3Fu) != 0)
                return true;
            if (cur.bs != prev.bs || cur.ws != prev.ws)
                return true;
            return false;
        }
        if (tier == 2)
        {
            if (gunfire)
            {
                promote_p0 = true;
                return true;
            }
            if (alive_chg || zfake_chg)
                return true;
            const bool enter_alert = !(prev.fl & kFlThreat) && (cur.fl & kFlThreat);
            const bool enter_combat = !(prev.cb & 1u) && (cur.cb & 1u);
            return enter_alert || enter_combat;
        }
        // tier == 3 (or settled corpse)
        if (alive_chg || zfake_chg)
            return true;
        return false;
    }

    static double sleep_heartbeat_interval_s(uint8_t tier, double still_s)
    {
        if (still_s < 2.0)
            return 0.0; // normal distance-tier rate
        if (tier == 0)
            return still_s >= 15.0 ? 2.0 : 1.0; // <40 m: 1 Hz @ 2s, 0.5 Hz @ 15s
        if (tier == 1)
            return still_s >= 30.0 ? 5.0 : 1.0; // <80 m: 1 Hz @ 2s, 0.2 Hz @ 30s
        return still_s >= 30.0 ? 10.0 : 1.0;    // >=80 m: 1 Hz @ 2s, 0.1 Hz @ 30s
    }

    void encode(const NpcSnapshot &snap, StrInterner &interner, double rx, double ry, double rz, double now,
                std::vector<std::string> &out_p0, std::vector<std::string> &out_p1, std::vector<std::string> &out_p2,
                size_t mtu_safe = kMtuSafe)
    {
        SharedSnapCache cache;
        prepare_shared_snap(snap, interner, cache);
        encode_shared(cache, -1, interner, rx, ry, rz, now, out_p0, out_p1, out_p2, mtu_safe);
    }

    void encode_shared(const SharedSnapCache &cache, int view_idx, StrInterner &interner, double rx, double ry,
                       double rz, double now, std::vector<std::string> &out_p0, std::vector<std::string> &out_p1,
                       std::vector<std::string> &out_p2, size_t mtu_safe = kMtuSafe)
    {
        if (str_peer.epoch() != 0 && str_peer.epoch() != interner.epoch())
            reset(interner.epoch());
        else
            str_peer.sync_epoch(interner.epoch());

        ++tick_;
        ++stats.ticks;

        const uint8_t vbit = view_idx >= 0 && view_idx < 8 ? static_cast<uint8_t>(1u << view_idx) : 0xFFu;
        auto in_view = [&](uint8_t mask) -> bool { return view_idx < 0 || (mask & vbit) != 0; };

        // Lookup-only scratch sets live in the encoder so their storage is reused across ticks. cur_uids and
        // next_active stay per call: their iteration order feeds the presence and despawn lists on the wire, and
        // that order depends on how each set was built.
        lost_scratch_.clear();
        lost_scratch_.insert(cache.lost_uids.begin(), cache.lost_uids.end());
        std::unordered_set<int32_t> &lost_set = lost_scratch_;
        std::unordered_set<int32_t> cur_uids;
        cur_uids.reserve(cache.npcs.size() * 2 + 8);
        for (const auto &srec : cache.npcs)
        {
            if (srec.st.uid != 0 && in_view(srec.st.view_mask))
                cur_uids.insert(srec.st.uid);
        }

        // Detect genuine despawns on full Host snapshots (not transient lost_uids)
        if (cache.has_radius)
        {
            std::unordered_set<int32_t> next_active = cur_uids;
            for (int32_t old_u : active_uids_)
            {
                if (cur_uids.count(old_u) == 0)
                {
                    if (lost_set.count(old_u) != 0)
                    {
                        next_active.insert(old_u); // transiently noData; retain until genuinely gone
                    }
                    else
                    {
                        despawn_tx_[old_u] = 2; // retransmit twice for UDP loss resilience
                        sent_.erase(old_u);
                        settled_uids_.erase(old_u);
                        ++stats.despawns;
                    }
                }
            }
            active_uids_ = std::move(next_active);
        }
        else
        {
            for (int32_t u : cur_uids)
                active_uids_.insert(u);
        }

        // Cancel despawn if UID re-appeared
        for (int32_t u : cur_uids)
            despawn_tx_.erase(u);

        std::vector<int32_t> despawn_now;
        for (auto it = despawn_tx_.begin(); it != despawn_tx_.end();)
        {
            despawn_now.push_back(it->first);
            if (--(it->second) == 0)
                it = despawn_tx_.erase(it);
            else
                ++it;
        }

        for (FlatRecs &lane : lane_npcs_)
            lane.clear();
        emitted_scratch_.clear();
        quiet_scratch_.clear();
        std::unordered_set<int32_t> &emitted_uids = emitted_scratch_;
        std::unordered_set<int32_t> &sleeping_or_settled_uids = quiet_scratch_;
        std::vector<std::string> late_join_looks;
        emitted_uids.reserve(cache.npcs.size() + 8);

        for (const SharedNpcRec &srec : cache.npcs)
        {
            const NpcState &n = srec.st;
            if (n.uid == 0 || !in_view(n.view_mask))
                continue;

            const double dx = static_cast<double>(n.x) - rx;
            const double dy = static_cast<double>(n.y) - ry;
            const double dz = static_cast<double>(n.zg) - rz;
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            uint8_t tier = distance_tier(dist);

            auto sit = sent_.find(n.uid);
            const bool first_seen = (sit == sent_.end());
            const bool is_dead = (n.fl & kFlAlive) == 0 && (n.fl & kFlZombFake) == 0;
            const bool join_wake =
                !first_seen && cache.join_wake_epoch != 0 && sit->second.wake_epoch != cache.join_wake_epoch;

            bool wake = first_seen || join_wake;
            bool promote_p0 = false;
            bool sleeping_now = false;
            bool settled_now = false;
            bool emit_settled_pose = false;
            bool emit_settled_keepalive = false;

            const bool has_cov_now = srec.cover_idx >= 0;
            const bool cov_changed = !first_seen && (has_cov_now != sit->second.has_cov ||
                                                     (has_cov_now && srec.cov_hash != sit->second.cov_hash));

            if (first_seen || join_wake)
            {
                if (is_dead)
                {
                    tier = 3;
                    if (n.settled)
                    {
                        emit_settled_pose = true;
                        settled_now = true;
                    }
                }
            }
            else if (is_dead)
            {
                // #8: Settled-Corpse Stop-Stream
                SentRec &sr = sit->second;
                const double speed_cm_s =
                    std::sqrt(static_cast<double>(n.vx) * n.vx + static_cast<double>(n.vy) * n.vy +
                              static_cast<double>(n.vz) * n.vz);
                const double dt_step =
                    (sr.last_sample_at > 0.0 && now > sr.last_sample_at) ? (now - sr.last_sample_at) : 0.033;
                const double dp_step =
                    std::hypot(static_cast<double>(n.x) - sr.last_sample_x, static_cast<double>(n.y) - sr.last_sample_y,
                               static_cast<double>(n.zg) - sr.last_sample_zg);
                const double implied_v = dp_step / (std::max)(0.016, dt_step);
                sr.last_sample_at = now;
                sr.last_sample_x = n.x;
                sr.last_sample_y = n.y;
                sr.last_sample_zg = n.zg;

                if (!sr.was_dead)
                {
                    sr.was_dead = true;
                    sr.corpse_settled = n.settled && speed_cm_s < 2.0 && implied_v < 2.0;
                    sr.settle_pulses_left = sr.corpse_settled ? 2 : 0;
                    emit_settled_pose = sr.corpse_settled;
                    settled_now = sr.corpse_settled;
                    sr.dead_still_since = (speed_cm_s < 2.0 && implied_v < 2.0) ? now : -1.0;
                    sr.corpse_ref_x = n.x;
                    sr.corpse_ref_y = n.y;
                    sr.corpse_ref_zg = n.zg;
                    if (sr.corpse_settled)
                        tier = 3;
                    wake = true;
                }
                else if (sr.corpse_settled)
                {
                    const double dp_ref = std::hypot(static_cast<double>(n.x) - sr.corpse_ref_x,
                                                     static_cast<double>(n.y) - sr.corpse_ref_y,
                                                     static_cast<double>(n.zg) - sr.corpse_ref_zg);
                    if (dp_ref >= 5.0 || speed_cm_s >= 2.0 || n.fl != sr.st.fl || n.hp != sr.st.hp ||
                        n.lk != sr.st.lk || srec.has_look)
                    {
                        sr.corpse_settled = false;
                        sr.settle_pulses_left = 0;
                        sr.dead_still_since = (speed_cm_s < 2.0 && implied_v < 2.0) ? now : -1.0;
                        sr.corpse_ref_x = n.x;
                        sr.corpse_ref_y = n.y;
                        sr.corpse_ref_zg = n.zg;
                        settled_uids_.erase(n.uid);
                        wake = true;
                    }
                    else if (sr.settle_pulses_left > 0)
                    {
                        --sr.settle_pulses_left;
                        emit_settled_pose = true;
                        settled_now = true;
                        tier = 3;
                    }
                    else
                    {
                        settled_now = true;
                        tier = 3;
                        if (now - sr.last_sent_at < 5.0 - 1e-6)
                        {
                            sleeping_or_settled_uids.insert(n.uid);
                            ++stats.npcs_skipped;
                            ++stats.npcs_settled_skip;
                            continue;
                        }
                        emit_settled_keepalive = true;
                    }
                }
                else
                {
                    if (speed_cm_s >= 2.0 || implied_v >= 2.0 || dp_step >= 1.0)
                    {
                        sr.dead_still_since = now;
                        sr.corpse_ref_x = n.x;
                        sr.corpse_ref_y = n.y;
                        sr.corpse_ref_zg = n.zg;
                    }
                    else if (sr.dead_still_since < 0.0)
                    {
                        sr.dead_still_since = now;
                        sr.corpse_ref_x = n.x;
                        sr.corpse_ref_y = n.y;
                        sr.corpse_ref_zg = n.zg;
                    }
                    else if (n.settled || (now - sr.dead_still_since > corpse_settle_s))
                    {
                        sr.corpse_settled = true;
                        sr.settle_pulses_left = 2; // emit 1st of 3 settled rest-pose pulses right now
                        emit_settled_pose = true;
                        settled_now = true;
                        tier = 3;
                        wake = true;
                    }
                    if (!emit_settled_pose)
                    {
                        wake = needs_wake(tier, n, sr.st, srec.has_bullet, promote_p0);
                        uint32_t div = tier_cadence_div(tier, false);
                        uint32_t phase = static_cast<uint32_t>(n.uid) % div;
                        bool cadence_due = (div <= 1) || ((tick_ % div) == phase);
                        if (!wake && !cadence_due)
                        {
                            ++stats.npcs_skipped;
                            continue;
                        }
                    }
                }
            }
            else
            {
                // #6: Living NPC — dirty check + stationary delta sleep with tiered backoff
                SentRec &sr = sit->second;
                const bool revived = sr.was_dead;
                if (revived)
                {
                    sr.was_dead = false;
                    sr.corpse_settled = false;
                    sr.settle_pulses_left = 0;
                    sr.dead_still_since = -1.0;
                    sr.still_since = now;
                    settled_uids_.erase(n.uid);
                    wake = true;
                }
                else
                {
                    const bool dirty = is_living_dirty(n, sr.st, srec.has_bullet, srec.has_fresh_montage,
                                                       srec.has_weapon, srec.has_look, cov_changed);
                    if (dirty)
                    {
                        sr.still_since = now;
                        wake = sr.st.sleeping || (tier == 0) || needs_wake(tier, n, sr.st, srec.has_bullet, promote_p0);
                        if (!wake)
                        {
                            uint32_t div = tier_cadence_div(tier, false);
                            uint32_t phase = static_cast<uint32_t>(n.uid) % div;
                            if ((div > 1) && ((tick_ % div) != phase))
                            {
                                ++stats.npcs_skipped;
                                continue;
                            }
                        }
                    }
                    else
                    {
                        if (sr.still_since < 0.0)
                            sr.still_since = now;
                        const double still_s = now - sr.still_since;
                        const double sleep_iv = sleep_heartbeat_interval_s(tier, still_s);
                        if (sleep_iv > 0.0)
                        {
                            sleeping_now = true;
                            if (now - sr.last_sent_at < sleep_iv - 1e-6)
                            {
                                sleeping_or_settled_uids.insert(n.uid);
                                ++stats.npcs_skipped;
                                ++stats.npcs_sleep_skip;
                                continue;
                            }
                        }
                        else
                        {
                            uint32_t div = tier_cadence_div(tier, false);
                            uint32_t phase = static_cast<uint32_t>(n.uid) % div;
                            if ((div > 1) && ((tick_ % div) != phase))
                            {
                                ++stats.npcs_skipped;
                                continue;
                            }
                        }
                    }
                }
            }

            if (wake && !first_seen && tier > 0)
                ++stats.wakes;

            uint8_t lane = kLaneP2;
            if (emit_settled_keepalive)
                lane = kLaneP2;
            else if (tier == 0 || promote_p0 || srec.has_bullet)
                lane = sleeping_now ? kLaneP2 : kLaneP0;
            else if (tier == 1 || (tier == 2 && wake))
                lane = sleeping_now ? kLaneP2 : kLaneP1;
            else
                lane = kLaneP2;

            if (settled_now)
                settled_uids_.insert(n.uid);
            else
                settled_uids_.erase(n.uid);

            emitted_uids.insert(n.uid);

            if (emit_settled_keepalive)
            {
                FlatRecs &out_recs = lane_npcs_[lane];
                encode_settled_keepalive(n.uid, tier, n.ext, out_recs.bytes);
                out_recs.seal();
                ++stats.npcs_delta;

                SentRec &sr = sent_[n.uid];
                sr.st.tier = tier;
                sr.st.settled = true;
                sr.st.sleeping = false;
                sr.last_sent_at = now;
                sr.last_lane = lane;
                sr.wake_epoch = cache.join_wake_epoch;
                continue;
            }

            bool force_key = first_seen || join_wake;
            if (!force_key)
            {
                const SentRec &sr = sit->second;
                if (lane != sr.last_lane)
                    force_key = true;
                else if (emit_settled_pose)
                    force_key = true;
                else if (now - sr.last_key_at >= keyframe_period_s)
                    force_key = true;
                else if (!fits_delta_i16(n.x, sr.st.x) || !fits_delta_i16(n.y, sr.st.y) ||
                         !fits_delta_i16(n.zg, sr.st.zg))
                    force_key = true;
            }

            FlatRecs &out_recs = lane_npcs_[lane];
            std::string &rec = out_recs.bytes;
            if (force_key)
            {
                // #5A: memcpy pre-encoded keyframe slice and patch tier/sleep/settled mask bits!
                const size_t rec_at = rec.size();
                rec.append(srec.key_rec);
                if (srec.key_rec.size() >= 6)
                {
                    uint16_t m = static_cast<uint16_t>(static_cast<uint8_t>(rec[rec_at + 4])) |
                                 (static_cast<uint16_t>(static_cast<uint8_t>(rec[rec_at + 5])) << 8);
                    m = static_cast<uint16_t>((m & ~(kF_TierMask | kF_Sleep | kF_Settled)) |
                                              ((tier & 3u) << kF_TierShift));
                    if (sleeping_now)
                        m |= kF_Sleep;
                    if (settled_now)
                        m |= kF_Settled;
                    rec[rec_at + 4] = static_cast<char>(m & 0xFFu);
                    rec[rec_at + 5] = static_cast<char>((m >> 8) & 0xFFu);
                }
                if (srec.sid_id != 0)
                    str_peer.note_used(srec.sid_id, lane == kLaneP0);
                if (srec.nsid_id != 0)
                    str_peer.note_used(srec.nsid_id, lane == kLaneP0);
                if (!srec.nm_is_num && srec.nm_str_id != 0)
                    str_peer.note_used(srec.nm_str_id, lane == kLaneP0);
                ++stats.npcs_key;
            }
            else
            {
                const NpcState *base_ptr = &sit->second.st;
                if (n.sid != base_ptr->sid || n.nm != base_ptr->nm || n.pid != base_ptr->pid || n.lk != base_ptr->lk)
                {
                    if (srec.sid_id != 0)
                        str_peer.note_used(srec.sid_id, lane == kLaneP0);
                    if (!srec.nm_is_num && srec.nm_str_id != 0)
                        str_peer.note_used(srec.nm_str_id, lane == kLaneP0);
                }
                if (n.nsid != base_ptr->nsid && srec.nsid_id != 0)
                    str_peer.note_used(srec.nsid_id, lane == kLaneP0);
                encode_npc_record_preinterned(n, base_ptr, false, tier, {sleeping_now, settled_now}, srec.sid_id,
                                              srec.nm_is_num, srec.nm_num, srec.nm_str_id, rec, srec.nsid_id);
                ++stats.npcs_delta;
            }

            out_recs.seal();

            // Late-join look seed: if first_seen/join_wake and snap.looks didn't carry this UID's look, check
            // look_cache
            if ((first_seen || join_wake) && !srec.has_look && cache.look_cache)
            {
                auto lcit = cache.look_cache->find(n.uid);
                if (lcit != cache.look_cache->end() && !lcit->second.empty())
                {
                    uint16_t lid = interner.intern(lcit->second);
                    str_peer.note_used(lid, false);
                    std::string lblob;
                    lblob.reserve(8);
                    BufW lw(lblob);
                    lw.u8(kSecLook);
                    lw.i32(n.uid);
                    lw.u16(lid);
                    late_join_looks.push_back(std::move(lblob));
                }
            }

            SentRec &sr = sent_[n.uid];
            sr.st = n;
            sr.st.tier = tier;
            sr.st.sleeping = sleeping_now;
            sr.st.settled = settled_now;
            sr.last_lane = lane;
            sr.last_sent_at = now;
            sr.wake_epoch = cache.join_wake_epoch;
            sr.has_cov = has_cov_now;
            sr.cov_hash = srec.cov_hash;
            if (first_seen)
            {
                sr.still_since = now;
                sr.last_sample_at = now;
                sr.last_sample_x = n.x;
                sr.last_sample_y = n.y;
                sr.last_sample_zg = n.zg;
                sr.was_dead = is_dead;
                if (is_dead)
                {
                    const double spd = std::sqrt(static_cast<double>(n.vx) * n.vx + static_cast<double>(n.vy) * n.vy +
                                                 static_cast<double>(n.vz) * n.vz);
                    sr.dead_still_since = spd < 2.0 ? now : -1.0;
                    sr.corpse_ref_x = n.x;
                    sr.corpse_ref_y = n.y;
                    sr.corpse_ref_zg = n.zg;
                    if (n.settled && spd < 2.0)
                    {
                        sr.corpse_settled = true;
                        sr.settle_pulses_left = 2;
                    }
                }
                else
                {
                    sr.dead_still_since = -1.0;
                }
            }
            if (force_key)
                sr.last_key_at = now;
        }

        // Slice-memcpy pre-encoded extra blobs per lane
        std::vector<std::string> extra_blobs[3];

        for (const auto &eb : cache.bullets)
        {
            if (cur_uids.count(eb.uid) != 0)
                extra_blobs[kLaneP0].push_back(eb.blob);
        }

        for (const auto &eb : cache.hits)
        {
            if (cur_uids.count(eb.uid) == 0)
                continue;
            uint8_t lane = kLaneP1;
            auto sit = sent_.find(eb.uid);
            if (sit != sent_.end() && sit->second.st.tier == 0)
                lane = kLaneP0;
            extra_blobs[lane].push_back(eb.blob);
        }

        for (const auto &eb : cache.montages)
        {
            if (cur_uids.count(eb.uid) == 0)
                continue;
            if (eb.is_retransmit && sleeping_or_settled_uids.count(eb.uid) != 0)
                continue;
            uint8_t lane = eb.is_retransmit ? kLaneP2 : kLaneP1;
            auto sit = sent_.find(eb.uid);
            if (!eb.is_retransmit && sit != sent_.end() && sit->second.st.tier == 0)
                lane = kLaneP0;
            str_peer.note_used(eb.str_id, lane == kLaneP0);
            extra_blobs[lane].push_back(eb.blob);
        }

        for (const auto &eb : cache.weapons)
        {
            if (cur_uids.count(eb.uid) == 0)
                continue;
            str_peer.note_used(eb.str_id, false);
            extra_blobs[kLaneP1].push_back(eb.blob);
        }

        for (const auto &eb : cache.covers)
        {
            if (emitted_uids.count(eb.uid) != 0)
                extra_blobs[kLaneP2].push_back(eb.blob);
        }

        for (const auto &eb : cache.looks)
        {
            if (cur_uids.count(eb.uid) == 0)
                continue;
            str_peer.note_used(eb.str_id, false);
            extra_blobs[kLaneP2].push_back(eb.blob);
        }
        for (auto &lb : late_join_looks)
            extra_blobs[kLaneP2].push_back(std::move(lb));

        // Nu filtered by view_mask -> P2
        if (!cache.nu.empty())
        {
            std::vector<const NuRec *> vnu;
            vnu.reserve(cache.nu.size());
            for (const auto &nr : cache.nu)
                if (in_view(nr.view_mask))
                    vnu.push_back(&nr);
            if (!vnu.empty())
            {
                std::string blob;
                blob.reserve(4 + vnu.size() * 6);
                BufW w(blob);
                w.u8(kSecNu);
                uint16_t cnt = static_cast<uint16_t>((std::min)(vnu.size(), size_t{256}));
                w.u16(cnt);
                for (uint16_t q = 0; q < cnt; ++q)
                {
                    w.i32(vnu[q]->uid);
                    w.u8(vnu[q]->has_qg ? 1 : 0);
                    if (vnu[q]->has_qg)
                        w.bytes(vnu[q]->qg.data(), 16);
                }
                extra_blobs[kLaneP2].push_back(std::move(blob));
            }
        }

        if (!cache.lost_blob.empty())
            extra_blobs[kLaneP2].push_back(cache.lost_blob);

        // Flush any newly-interned / requested T_STR definitions FIRST so they arrive before/with T_NPCB
        str_peer.flush_defs(interner, out_p0, out_p1, mtu_safe);

        bool send_presence = !active_uids_.empty() && (now - last_pres_at_ >= presence_period_s);
        std::vector<int32_t> pres_list;
        if (send_presence)
        {
            last_pres_at_ = now;
            pres_list.reserve(active_uids_.size());
            for (int32_t u : active_uids_)
                if (settled_uids_.count(u) == 0)
                    pres_list.push_back(u);
            if (pres_list.empty())
                send_presence = false;
        }

        // Helper to emit chunked <= mtu_safe T_NPCB datagrams for a lane
        auto emit_lane = [&](uint8_t lane, std::vector<std::string> &out_dgs, bool attach_despawns,
                             bool attach_presence) {
            const FlatRecs &npcs = lane_npcs_[lane];
            const auto &extras = extra_blobs[lane];
            bool has_work = !npcs.empty() || !extras.empty() || (attach_despawns && !despawn_now.empty()) ||
                            (attach_presence && !pres_list.empty());
            if (!has_work)
                return;

            size_t ni = 0, ei = 0, di = 0, pi = 0;
            bool first_chunk = true;
            while (first_chunk || ni < npcs.size() || ei < extras.size() ||
                   (attach_despawns && di < despawn_now.size()) || (attach_presence && pi < pres_list.size()))
            {
                first_chunk = false;
                std::string dg;
                dg.reserve((std::min)(mtu_safe, size_t{1200}));
                dg.append("S2", 2);
                dg.push_back(static_cast<char>(kProtoVer));
                dg.push_back(static_cast<char>(kTypeNpcB));
                BufW w(dg);
                w.u8(kBinVer);
                size_t fl_pos = dg.size();
                uint8_t pkt_fl = static_cast<uint8_t>((lane & 3u) << kPktLaneShift);
                if (cache.has_radius)
                    pkt_fl |= kPktHasRadius;
                w.u8(pkt_fl);
                w.u16(interner.epoch());
                w.u32(++lane_seq_[lane]);
                w.i64(cache.host_ms);
                size_t nc_pos = dg.size();
                w.u16(0); // npc_count placeholder
                size_t dc_pos = dg.size();
                w.u16(0); // despawn_count placeholder
                if (cache.has_radius)
                {
                    w.u32(static_cast<uint32_t>(std::llround((std::max)(0.0, cache.host_r))));
                    w.u16(static_cast<uint16_t>(std::clamp(cache.hp_scale, 1, 65535)));
                }

                uint16_t nc = 0, dc = 0;
                while (ni < npcs.size())
                {
                    const std::string_view rec = npcs.at(ni);
                    if ((nc > 0 || dc > 0) && dg.size() + rec.size() > mtu_safe)
                        break;
                    dg.append(rec);
                    ++nc;
                    ++ni;
                }
                if (attach_despawns)
                {
                    while (di < despawn_now.size())
                    {
                        if ((nc > 0 || dc > 0) && dg.size() + 4 > mtu_safe)
                            break;
                        w.i32(despawn_now[di]);
                        ++dc;
                        ++di;
                    }
                }
                if (attach_presence && pi < pres_list.size())
                {
                    size_t avail = dg.size() + 2 <= mtu_safe ? (mtu_safe - dg.size() - 2) / 4 : 0;
                    if (avail > 0 || (nc == 0 && dc == 0))
                    {
                        uint16_t pc =
                            static_cast<uint16_t>((std::min)(pres_list.size() - pi, (std::max)(avail, size_t{1})));
                        pkt_fl |= kPktIsPresence;
                        w.u16(pc);
                        for (uint16_t q = 0; q < pc; ++q)
                            w.i32(pres_list[pi++]);
                    }
                }
                if (ei < extras.size())
                {
                    bool any_extra = false;
                    while (ei < extras.size())
                    {
                        const auto &eb = extras[ei];
                        size_t need = eb.size() + 1; // +1 for kSecEnd
                        if ((nc > 0 || dc > 0 || any_extra) && dg.size() + need > mtu_safe)
                            break;
                        dg.append(eb);
                        any_extra = true;
                        ++ei;
                    }
                    if (any_extra)
                    {
                        pkt_fl |= kPktHasExtra;
                        w.u8(kSecEnd);
                    }
                }
                dg[fl_pos] = static_cast<char>(pkt_fl);
                dg[nc_pos] = static_cast<char>(nc & 0xFFu);
                dg[nc_pos + 1] = static_cast<char>((nc >> 8) & 0xFFu);
                dg[dc_pos] = static_cast<char>(dc & 0xFFu);
                dg[dc_pos + 1] = static_cast<char>((dc >> 8) & 0xFFu);
                if (lane == kLaneP0)
                {
                    ++stats.p0_dgs;
                    stats.p0_bytes += dg.size();
                }
                else if (lane == kLaneP1)
                {
                    ++stats.p1_dgs;
                    stats.p1_bytes += dg.size();
                }
                else
                {
                    ++stats.p2_dgs;
                    stats.p2_bytes += dg.size();
                }
                out_dgs.push_back(std::move(dg));
            }
        };

        emit_lane(kLaneP0, out_p0, true, false);
        emit_lane(kLaneP1, out_p1, false, false);
        emit_lane(kLaneP2, out_p2, false, send_presence);
    }

  private:
    struct SentRec
    {
        NpcState st;
        double last_key_at = -1e9;
        double last_sent_at = -1e9;
        double still_since = -1.0;
        double dead_still_since = -1.0;
        double last_sample_at = -1.0;
        int32_t last_sample_x = 0, last_sample_y = 0, last_sample_zg = 0;
        int32_t corpse_ref_x = 0, corpse_ref_y = 0, corpse_ref_zg = 0;
        bool corpse_settled = false;
        uint8_t settle_pulses_left = 0;
        bool was_dead = false;
        uint64_t cov_hash = 0;
        bool has_cov = false;
        uint32_t wake_epoch = 0;
        uint8_t last_lane = 0xFF;
    };

    // One lane's NPC records in a single buffer: record i spans [ends[i - 1], ends[i]).
    struct FlatRecs
    {
        std::string bytes;
        std::vector<uint32_t> ends;

        void clear()
        {
            bytes.clear();
            ends.clear();
        }
        void seal()
        {
            ends.push_back(static_cast<uint32_t>(bytes.size()));
        }
        size_t size() const
        {
            return ends.size();
        }
        bool empty() const
        {
            return ends.empty();
        }
        std::string_view at(size_t i) const
        {
            const size_t from = i == 0 ? 0 : ends[i - 1];
            return std::string_view(bytes).substr(from, ends[i] - from);
        }
    };

    uint64_t tick_ = 0;
    std::array<uint32_t, 3> lane_seq_{};
    double last_pres_at_ = -1e9;
    FlatRecs lane_npcs_[3];
    std::unordered_set<int32_t> lost_scratch_;
    std::unordered_set<int32_t> emitted_scratch_;
    std::unordered_set<int32_t> quiet_scratch_;
    std::unordered_map<int32_t, SentRec> sent_;
    std::unordered_set<int32_t> active_uids_;
    std::unordered_set<int32_t> settled_uids_;
    std::unordered_map<int32_t, uint8_t> despawn_tx_;
};

// ============================================================================
// Decoupled Pending Binary Delta Batch (Network Thread -> Game Thread Consume)
// ============================================================================

inline void append_npc_csv_row(const NpcState &s, std::string &nn)
{
    char b[384];
    int yaw_i = dequantize_yaw_deg_i(s.yaw_q);
    if (s.ext)
    {
        std::snprintf(b, sizeof b, "%d,%d,%s,%d,%d,%d,%d,%d,%d,%u,%u,%08x,%d,%u,%u,%d,%d,%d,%d,%d,%s", s.uid, s.pid,
                      s.nm.empty() ? "0" : s.nm.c_str(), s.x, s.y, s.zg, yaw_i, (int)s.vx, (int)s.vy, s.fl,
                      (unsigned)s.hp, s.lk, (int)s.eq, (unsigned)s.ls, s.cb, s.bs, s.ws, s.fx, s.fy, s.fz,
                      s.sid.empty() ? "-" : s.sid.c_str());
    }
    else
    {
        std::snprintf(b, sizeof b, "%d,%d,%s,%d,%d,%d,%d,%d,%d,%u,%u,%08x", s.uid, s.pid,
                      s.nm.empty() ? "0" : s.nm.c_str(), s.x, s.y, s.zg, yaw_i, (int)s.vx, (int)s.vy, s.fl,
                      (unsigned)s.hp, s.lk);
    }
    nn.push_back(';');
    nn.append(b);
    if (s.ext && s.has_qg)
    {
        nn.push_back(',');
        nn.append(bytes_to_hex(s.qg.data(), 16, true));
    }
}

inline void append_montage_csv(const MontageRec &m, std::string &nn)
{
    char kc = m.kind == 1 ? 'w' : m.kind == 2 ? 'o' : 'b';
    char mb[64];
    std::snprintf(mb, sizeof mb, ";m%d,%c,%d,%d,", m.uid, kc, m.seq, m.pos_ms);
    nn.append(mb);
    if (m.has_rate)
    {
        char rb[20];
        std::snprintf(rb, sizeof rb, "r%d,", (int)m.rate_milli);
        nn.append(rb);
    }
    if (!m.nx.empty())
    {
        nn.push_back('x');
        for (size_t q = 0; q < m.nx.size(); ++q)
        {
            if (q)
                nn.push_back('.');
            nn += std::to_string((int)m.nx[q]);
        }
        nn.push_back(',');
    }
    if (m.loop_hold)
        nn.append("h1,");
    nn.append(m.path);
}

inline void append_hit_csv(const HitReactRec &hr, std::string &nn)
{
    if (hr.uid == 0 || hr.seq == 0)
        return;
    char hb[64];
    std::snprintf(hb, sizeof hb, ";j%d,%u,%u,%d,%d", hr.uid, (unsigned)hr.seq, (unsigned)hr.part, (int)hr.dir_cdeg,
                  (int)hr.v_cdeg);
    nn.append(hb);
}

inline void append_nsid_csv(int32_t uid, const std::string &nsid, std::string &nn)
{
    if (nsid.empty())
        return;
    nn += ";n";
    nn += std::to_string(uid);
    nn.push_back(',');
    for (char c : nsid)
        if (c != ',' && c != ';')
            nn.push_back(c);
}

inline void append_weapon_csv(const WeaponRec &wr, std::string &nn)
{
    nn += ";w";
    nn += std::to_string(wr.uid);
    nn.push_back(',');
    nn += wr.sid.empty() ? "-" : wr.sid;
}

inline void append_cover_csv(const CoverRec &cr, std::string &nn)
{
    nn += ";v";
    nn += std::to_string(cr.uid);
    nn.push_back(',');
    nn += bytes_to_hex(cr.raw.data(), 160, false);
    nn.push_back(',');
    nn += std::to_string((int)cr.pp);
    nn.push_back(',');
    nn += std::to_string((int)cr.pv);
}

inline void append_bullet_csv(const BulletRec &br, std::string &nn)
{
    char bb[96];
    std::snprintf(bb, sizeof bb, ";b%d,%d,%u,%d,%d,%d,%d,%u", br.uid, br.seq, (unsigned)br.age_ms, br.sx, br.sy, br.sz,
                  (int)br.f, (unsigned)br.n);
    nn.append(bb);
    for (int q = 0; q < 3 * br.n; ++q)
    {
        nn.push_back(',');
        nn += std::to_string(br.d[(size_t)q]);
    }
}

// Render legacy ASCII #NN: / #NL: from a binary NpcSnapshot off the game thread (for netbin=0 / legacy peers).
inline bool render_legacy_nn_nl(const NpcSnapshot &snap, int view_idx, std::string &nn_tag, std::string &nl_tag)
{
    nn_tag.clear();
    nl_tag.clear();
    const uint8_t vbit = view_idx >= 0 && view_idx < 8 ? static_cast<uint8_t>(1u << view_idx) : 0xFFu;
    auto in_view = [&](uint8_t mask) -> bool { return view_idx < 0 || (mask & vbit) != 0; };

    std::unordered_set<int32_t> uids;
    std::string nn;
    nn.reserve(512 + snap.npcs.size() * 96);
    nn += "#NN:t";
    nn += std::to_string(snap.host_ms > 0 ? snap.host_ms : 1);
    if (snap.has_radius && snap.host_r > 0.0)
    {
        nn += ";r";
        nn += std::to_string(static_cast<long long>(std::llround(snap.host_r)));
    }
    if (snap.hp_scale == 10000)
        nn += ";h4";
    else if (snap.hp_scale == 1000)
        nn += ";h3";

    bool any_body = false;
    for (const NpcState &s : snap.npcs)
    {
        if (s.uid == 0 || !in_view(s.view_mask))
            continue;
        uids.insert(s.uid);
        append_npc_csv_row(s, nn);
        any_body = true;
    }

    bool any_nu = false;
    for (const NuRec &nr : snap.nu)
    {
        if (!in_view(nr.view_mask))
            continue;
        if (!any_nu)
        {
            nn += ";u";
            any_nu = true;
        }
        else
            nn.push_back(',');
        nn += std::to_string(nr.uid);
        if (nr.has_qg)
        {
            nn.push_back('/');
            nn += bytes_to_hex(nr.qg.data(), 16, true);
        }
    }

    if (!snap.lost_uids.empty())
    {
        nn += ";l";
        for (size_t i = 0; i < snap.lost_uids.size(); ++i)
        {
            if (i)
                nn.push_back(',');
            nn += std::to_string(snap.lost_uids[i]);
        }
    }

    for (const auto &m : snap.montages)
        if (uids.count(m.uid) != 0)
            append_montage_csv(m, nn);
    for (const auto &wr : snap.weapons)
        if (uids.count(wr.uid) != 0)
            append_weapon_csv(wr, nn);
    for (const auto &cr : snap.covers)
        if (uids.count(cr.uid) != 0)
            append_cover_csv(cr, nn);
    for (const auto &br : snap.bullets)
        if (uids.count(br.uid) != 0)
            append_bullet_csv(br, nn);
    for (const auto &hr : snap.hits)
        if (uids.count(hr.uid) != 0)
            append_hit_csv(hr, nn);
    for (const auto &n : snap.npcs)
        if (uids.count(n.uid) != 0 && !n.nsid.empty())
            append_nsid_csv(n.uid, n.nsid, nn);

    if (!any_body && !any_nu && snap.lost_uids.empty() && !(snap.has_radius && snap.host_r > 0.0))
        return false;

    nn_tag = std::move(nn);

    bool any_nl = false;
    for (const auto &lr : snap.looks)
    {
        if (uids.count(lr.uid) == 0)
            continue;
        if (!any_nl)
        {
            nl_tag = "#NL:";
            any_nl = true;
        }
        else
            nl_tag.push_back(';');
        nl_tag += std::to_string(lr.uid);
        nl_tag.push_back('=');
        nl_tag += lr.look;
    }
    return true;
}

struct BinDeltaBatch
{
    static constexpr size_t kMaxVecCap = kMaxExtraVecCap;

    bool reset_before = false;
    bool dirty = false;
    int64_t host_ms = 0;
    bool has_radius = false;
    double host_r = 0.0;
    int hp_scale = 100;
    std::unordered_map<int32_t, NpcState> dirty_rows;
    std::unordered_set<int32_t> despawns;
    std::unordered_map<int32_t, int8_t> presence;    // uid -> tier (-1 if unknown)
    std::unordered_map<int32_t, uint8_t> pres_flags; // uid -> bit0=sleeping, bit1=settled
    std::vector<MontageRec> montages;
    std::vector<WeaponRec> weapons;
    std::vector<BulletRec> bullets;
    std::vector<CoverRec> covers;
    std::vector<LookRec> looks;
    std::vector<NuRec> nu;
    std::vector<int32_t> lost;
    std::vector<HitReactRec> hits;

    bool empty() const
    {
        return !dirty;
    }

    void clear()
    {
        reset_before = false;
        dirty = false;
        host_ms = 0;
        has_radius = false;
        host_r = 0.0;
        hp_scale = 100;
        dirty_rows.clear();
        despawns.clear();
        presence.clear();
        pres_flags.clear();
        montages.clear();
        weapons.clear();
        bullets.clear();
        covers.clear();
        looks.clear();
        nu.clear();
        lost.clear();
        hits.clear();
    }

    void merge(BinDeltaBatch &&rhs)
    {
        if (rhs.reset_before)
            clear();
        if (!rhs.dirty)
            return;
        dirty = true;
        if (rhs.host_ms > 0)
            host_ms = (host_ms == 0) ? rhs.host_ms : (std::max)(host_ms, rhs.host_ms);
        if (rhs.has_radius && rhs.host_r > 0.0)
        {
            has_radius = true;
            host_r = rhs.host_r;
        }
        if (rhs.hp_scale > 0 && (rhs.hp_scale != 100 || hp_scale == 100))
            hp_scale = rhs.hp_scale;

        for (auto &[uid, st] : rhs.dirty_rows)
        {
            despawns.erase(uid);
            auto it = dirty_rows.find(uid);
            if (it == dirty_rows.end() || st.last_host_ms == 0 || it->second.last_host_ms == 0 ||
                st.last_host_ms >= it->second.last_host_ms)
            {
                if (!st.settled && !st.sleeping)
                    pres_flags.erase(uid);
                dirty_rows[uid] = std::move(st);
            }
        }
        for (int32_t du : rhs.despawns)
        {
            dirty_rows.erase(du);
            presence.erase(du);
            pres_flags.erase(du);
            despawns.insert(du);
        }
        for (const auto &[pu, tier] : rhs.presence)
        {
            if (despawns.count(pu) == 0)
            {
                presence[pu] = tier;
                auto pfit = rhs.pres_flags.find(pu);
                if (pfit != rhs.pres_flags.end())
                    pres_flags[pu] = pfit->second;
                else
                    pres_flags.erase(pu);
            }
        }
        auto append_cap = [](auto &dst, auto &src) {
            for (auto &item : src)
                dst.push_back(std::move(item));
            if (dst.size() > kMaxVecCap)
                dst.erase(dst.begin(), dst.begin() + static_cast<ptrdiff_t>(dst.size() - kMaxVecCap));
        };
        append_cap(montages, rhs.montages);
        append_cap(weapons, rhs.weapons);
        append_cap(bullets, rhs.bullets);
        append_cap(covers, rhs.covers);
        append_cap(looks, rhs.looks);
        append_cap(nu, rhs.nu);
        append_cap(lost, rhs.lost);
        append_cap(hits, rhs.hits);
    }

    // Non-destructive render to #NN:... and #NL:... for local Client s2n_nat.cpp consumption.
    // Strips despawned UIDs from presence and emits ;k BEFORE ;d so delayed presence never cancels a P0 despawn.
    bool render(std::string &nn_tag, std::string &nl_tag) const
    {
        nn_tag.clear();
        nl_tag.clear();
        if (!dirty)
            return false;

        std::string nn;
        nn.reserve(1024);
        nn += "#NN:p1";
        if (host_ms > 0)
        {
            nn += ";t";
            nn += std::to_string(host_ms);
        }
        if (has_radius && host_r > 0.0)
        {
            nn += ";r";
            nn += std::to_string(static_cast<long long>(std::llround(host_r)));
        }
        if (hp_scale == 10000)
            nn += ";h4";
        else if (hp_scale == 1000)
            nn += ";h3";

        std::string ztok;
        for (const auto &[u, s] : dirty_rows)
        {
            (void)u;
            append_npc_csv_row(s, nn);
            if (!ztok.empty())
                ztok.push_back(',');
            ztok += std::to_string(s.uid);
            ztok.push_back(':');
            ztok.push_back(static_cast<char>('0' + (s.tier & 3u)));
            if (s.settled)
                ztok.push_back('c');
            else if (s.sleeping)
                ztok.push_back('s');
        }

        if (!ztok.empty())
        {
            nn += ";z";
            nn += ztok;
        }

        // Emit ;k BEFORE ;d and strip any despawned UIDs from ;k
        if (!presence.empty())
        {
            std::string ktok;
            for (const auto &[pu, tier] : presence)
            {
                if (despawns.count(pu) != 0)
                    continue;
                if (!ktok.empty())
                    ktok.push_back(',');
                ktok += std::to_string(pu);
                if (tier >= 0)
                {
                    ktok.push_back(':');
                    ktok.push_back(static_cast<char>('0' + (static_cast<uint8_t>(tier) & 3u)));
                    auto pfit = pres_flags.find(pu);
                    if (pfit != pres_flags.end())
                    {
                        if (pfit->second & 2u)
                            ktok.push_back('c');
                        else if (pfit->second & 1u)
                            ktok.push_back('s');
                    }
                }
            }
            if (!ktok.empty())
            {
                nn += ";k";
                nn += ktok;
            }
        }

        if (!despawns.empty())
        {
            nn += ";d";
            bool first = true;
            for (int32_t du : despawns)
            {
                if (!first)
                    nn.push_back(',');
                first = false;
                nn += std::to_string(du);
            }
        }

        if (!nu.empty())
        {
            nn += ";u";
            for (size_t i = 0; i < nu.size(); ++i)
            {
                if (i)
                    nn.push_back(',');
                nn += std::to_string(nu[i].uid);
                if (nu[i].has_qg)
                {
                    nn.push_back('/');
                    nn += bytes_to_hex(nu[i].qg.data(), 16, true);
                }
            }
        }

        if (!lost.empty())
        {
            nn += ";l";
            for (size_t i = 0; i < lost.size(); ++i)
            {
                if (i)
                    nn.push_back(',');
                nn += std::to_string(lost[i]);
            }
        }

        for (const auto &m : montages)
            append_montage_csv(m, nn);
        for (const auto &wr : weapons)
            append_weapon_csv(wr, nn);
        for (const auto &cr : covers)
            append_cover_csv(cr, nn);
        for (const auto &br : bullets)
            append_bullet_csv(br, nn);
        for (const auto &hr : hits)
            append_hit_csv(hr, nn);
        for (const auto &[du, s] : dirty_rows)
            if (!s.nsid.empty())
                append_nsid_csv(du, s.nsid, nn);

        nn_tag = std::move(nn);

        if (!looks.empty())
        {
            std::string nl = "#NL:";
            for (size_t i = 0; i < looks.size(); ++i)
            {
                if (i)
                    nl.push_back(';');
                nl += std::to_string(looks[i].uid);
                nl.push_back('=');
                nl += looks[i].look;
            }
            nl_tag = std::move(nl);
        }
        return true;
    }
};

// ============================================================================
// Client Binary NPC Decoder (Assembler side)
// ============================================================================

class NpcBinDecoder
{
  public:
    void reset()
    {
        lane_seq_.fill(0);
        has_lane_seq_.fill(false);
        baselines_.clear();
        despawn_host_ms_.clear();
        clear_pending();
        pending_sid_ids_.clear();
        pending_nm_ids_.clear();
        pending_nsid_ids_.clear();
        pending_look_ids_.clear();
        pending_wpn_ids_.clear();
        pending_mon_ids_.clear();
        resolve_deferred_ = false;
        last_host_ms_ = 0;
        host_r_ = 0.0;
        has_radius_ = false;
        hp_scale_ = 100;
        has_any_ = false;
    }

    void on_str_epoch_change()
    {
        has_lane_seq_.fill(false);
        lane_seq_.fill(0);
        baselines_.clear();
        despawn_host_ms_.clear();
        pending_sid_ids_.clear();
        pending_nm_ids_.clear();
        pending_nsid_ids_.clear();
        pending_look_ids_.clear();
        pending_wpn_ids_.clear();
        pending_mon_ids_.clear();
        resolve_deferred_ = false;
    }

    // Marks every cached NPC row for full re-emit on the next extract.
    void mark_all_dirty()
    {
        for (const auto &kv : baselines_)
            dirty_uids_.insert(kv.first);
        if (!baselines_.empty())
            dirty_ = true;
    }

    void clear_pending()
    {
        dirty_uids_.clear();
        pending_despawns_.clear();
        pending_presence_.clear();
        pending_montages_.clear();
        pending_weapons_.clear();
        pending_bullets_.clear();
        pending_covers_.clear();
        pending_looks_.clear();
        pending_nu_.clear();
        pending_lost_.clear();
        pending_hits_.clear();
        pending_host_ms_ = 0;
        dirty_ = false;
    }

    bool has_pending_render() const
    {
        return dirty_;
    }

    size_t npc_count() const
    {
        return baselines_.size();
    }

    const NpcState *find(int32_t uid) const
    {
        auto it = baselines_.find(uid);
        return it == baselines_.end() ? nullptr : &it->second;
    }

    // Resolve any strings that arrived late via T_STR resend.
    //
    // The look, weapon and montage loops move a resolved record into its pending queue. A queue already at
    // kMaxExtraVecCap leaves the record in its pending_*_ids_ map instead, so nothing is lost and both containers stay
    // bounded; feed() retries it once the net thread has drained the queue.
    void resolve_pending(StrTable &str_tab)
    {
        resolve_deferred_ = false;
        for (auto it = pending_sid_ids_.begin(); it != pending_sid_ids_.end();)
        {
            if (const std::string *sv = str_tab.peek(it->second))
            {
                auto bit = baselines_.find(it->first);
                if (bit != baselines_.end())
                {
                    bit->second.sid = *sv;
                    dirty_uids_.insert(it->first);
                    dirty_ = true;
                }
                it = pending_sid_ids_.erase(it);
            }
            else
                ++it;
        }
        for (auto it = pending_nm_ids_.begin(); it != pending_nm_ids_.end();)
        {
            if (const std::string *sv = str_tab.peek(it->second))
            {
                auto bit = baselines_.find(it->first);
                if (bit != baselines_.end())
                {
                    bit->second.nm = *sv;
                    dirty_uids_.insert(it->first);
                    dirty_ = true;
                }
                it = pending_nm_ids_.erase(it);
            }
            else
                ++it;
        }
        for (auto it = pending_nsid_ids_.begin(); it != pending_nsid_ids_.end();)
        {
            if (const std::string *sv = str_tab.peek(it->second))
            {
                auto bit = baselines_.find(it->first);
                if (bit != baselines_.end())
                {
                    bit->second.nsid = *sv;
                    dirty_uids_.insert(it->first);
                    dirty_ = true;
                }
                it = pending_nsid_ids_.erase(it);
            }
            else
                ++it;
        }
        for (auto it = pending_look_ids_.begin(); it != pending_look_ids_.end();)
        {
            if (const std::string *sv = str_tab.peek(it->second))
            {
                if (pending_looks_.size() >= kMaxExtraVecCap)
                {
                    resolve_deferred_ = true;
                    break;
                }
                pending_looks_.push_back({it->first, *sv, it->second});
                dirty_ = true;
                it = pending_look_ids_.erase(it);
            }
            else
                ++it;
        }
        for (auto it = pending_wpn_ids_.begin(); it != pending_wpn_ids_.end();)
        {
            if (const std::string *sv = str_tab.peek(it->second))
            {
                if (pending_weapons_.size() >= kMaxExtraVecCap)
                {
                    resolve_deferred_ = true;
                    break;
                }
                pending_weapons_.push_back({it->first, *sv, it->second});
                dirty_ = true;
                it = pending_wpn_ids_.erase(it);
            }
            else
                ++it;
        }
        for (auto it = pending_mon_ids_.begin(); it != pending_mon_ids_.end();)
        {
            if (const std::string *sv = str_tab.peek(it->path_id))
            {
                if (pending_montages_.size() >= kMaxExtraVecCap)
                {
                    resolve_deferred_ = true;
                    break;
                }
                it->path = *sv;
                pending_montages_.push_back(std::move(*it));
                dirty_ = true;
                it = pending_mon_ids_.erase(it);
            }
            else
                ++it;
        }
    }

    enum class Reject : uint8_t
    {
        none,      // the last feed() was accepted
        malformed, // truncated, wrong version or unknown section
        over_cap   // a section would grow its pending queue past kMaxExtraVecCap
    };

    Reject last_reject() const
    {
        return reject_;
    }

    // Unresolved montages dropped (oldest first) because their queue was full, since construction.
    uint64_t mon_dropped() const
    {
        return mon_dropped_;
    }

    bool feed(std::string_view dg, StrTable &str_tab, double now)
    {
        reject_ = Reject::malformed;
        const bool ok = feed_datagram(dg, str_tab, now);
        if (ok)
            reject_ = Reject::none;
        return ok;
    }

  private:
    // True when `incoming` more records would push a pending queue past the cap; the datagram is then refused
    // so a peer cannot make the queues grow faster than the net thread drains them.
    //
    // Everything decoded before the refusing record stays applied, as it does for a truncated datagram. That is
    // deliberate: the NPC records and earlier sections are individually valid, and the sender's later deltas are
    // encoded against them, so discarding them would leave the baselines behind the sender and corrupt every
    // following delta for those NPCs. Only the refusing record and what follows it in the datagram are lost.
    bool over_cap(size_t pending, size_t incoming = 1)
    {
        if (pending + incoming <= kMaxExtraVecCap)
            return false;
        reject_ = Reject::over_cap;
        return true;
    }

    bool feed_datagram(std::string_view dg, StrTable &str_tab, double now)
    {
        (void)now;
        if (dg.size() < 24 || dg[0] != 'S' || dg[1] != '2' || static_cast<uint8_t>(dg[2]) != kProtoVer ||
            static_cast<uint8_t>(dg[3]) != kTypeNpcB)
            return false;
        BufR r(dg.substr(4));
        uint8_t ver = 0, pkt_fl = 0;
        uint16_t ep = 0, nc = 0, dc = 0;
        uint32_t seq = 0;
        int64_t host_ms = 0;
        if (!r.u8(ver) || ver != kBinVer || !r.u8(pkt_fl) || !r.u16(ep) || !r.u32(seq) || !r.i64(host_ms) ||
            !r.u16(nc) || !r.u16(dc))
            return false;

        uint8_t lane = static_cast<uint8_t>((pkt_fl & kPktLaneMask) >> kPktLaneShift);
        if (lane >= 3)
            lane = kLaneP2;

        // Reset lane sequences and baselines cleanly BEFORE checking lane_seq_ when string epoch changes!
        if (ep != 0 && str_tab.epoch() != 0 && ep != str_tab.epoch())
            on_str_epoch_change();

        // Per-lane monotonic sequence check (allows cross-lane reordering without false drops)
        if (has_lane_seq_[lane] && static_cast<int32_t>(seq - lane_seq_[lane]) <= 0)
            return true; // stale duplicate in same lane; valid packet, ignore
        lane_seq_[lane] = seq;
        has_lane_seq_[lane] = true;

        str_tab.ensure_epoch(ep);
        if (resolve_deferred_)
            resolve_pending(str_tab);
        if (host_ms > last_host_ms_)
            last_host_ms_ = host_ms;

        if (pkt_fl & kPktHasRadius)
        {
            uint32_t rc = 0;
            uint16_t hs = 100;
            if (!r.u32(rc) || !r.u16(hs))
                return false;
            if (rc > 0)
            {
                host_r_ = static_cast<double>(rc);
                has_radius_ = true;
            }
            if (hs > 0)
                hp_scale_ = hs;
        }

        // Everything applied above stays applied however this datagram ends, so every exit, including each early
        // `return false`, must leave the decoder marked pending.
        bool any_applied = false;
        struct MarkPending
        {
            NpcBinDecoder &dec;
            int64_t host_ms;
            const bool &applied;
            ~MarkPending()
            {
                if (!applied)
                    return;
                if (host_ms > 0)
                    dec.pending_host_ms_ =
                        (dec.pending_host_ms_ == 0) ? host_ms : (std::max)(dec.pending_host_ms_, host_ms);
                dec.has_any_ = true;
                dec.dirty_ = true;
            }
        } mark_pending{*this, host_ms, any_applied};
        for (uint16_t i = 0; i < nc; ++i)
        {
            NpcState st;
            DecodedNpcMeta meta;
            if (!decode_npc_record(r, str_tab, baselines_, st, meta, host_ms, &despawn_host_ms_))
                return false;
            if (meta.ok)
            {
                any_applied = true;
                if (meta.presence_only)
                    pending_presence_.insert(meta.uid);
                else
                    dirty_uids_.insert(meta.uid);
                pending_despawns_.erase(meta.uid);
                despawn_host_ms_.erase(meta.uid);
                if (meta.has_ident)
                {
                    if (meta.pending_sid_id != 0)
                        pending_sid_ids_[meta.uid] = meta.pending_sid_id;
                    else
                        pending_sid_ids_.erase(meta.uid);
                    if (meta.pending_nm_id != 0)
                        pending_nm_ids_[meta.uid] = meta.pending_nm_id;
                    else
                        pending_nm_ids_.erase(meta.uid);
                }
                if (meta.has_nsid)
                {
                    if (meta.pending_nsid_id != 0)
                        pending_nsid_ids_[meta.uid] = meta.pending_nsid_id;
                    else
                        pending_nsid_ids_.erase(meta.uid);
                }
                else if (meta.full_reset)
                {
                    pending_nsid_ids_.erase(meta.uid);
                }
            }
        }

        for (uint16_t i = 0; i < dc; ++i)
        {
            int32_t du = 0;
            if (!r.i32(du))
                return false;
            if (du > 0)
            {
                auto bit = baselines_.find(du);
                if (host_ms > 0 && bit != baselines_.end() && bit->second.last_host_ms > host_ms)
                    continue; // ignore stale despawn older than a newer NPC update
                any_applied = true;
                baselines_.erase(du);
                dirty_uids_.erase(du);
                pending_presence_.erase(du);
                pending_sid_ids_.erase(du);
                pending_nm_ids_.erase(du);
                pending_nsid_ids_.erase(du);
                pending_look_ids_.erase(du);
                pending_wpn_ids_.erase(du);
                pending_despawns_.insert(du);
                if (host_ms > 0)
                {
                    if (despawn_host_ms_.size() > 4096)
                    {
                        for (auto dit = despawn_host_ms_.begin(); dit != despawn_host_ms_.end();)
                            dit = (last_host_ms_ - dit->second > 30000) ? despawn_host_ms_.erase(dit) : std::next(dit);
                        if (despawn_host_ms_.size() > 4096)
                            despawn_host_ms_.clear();
                    }
                    despawn_host_ms_[du] = host_ms;
                }
            }
        }

        if (pkt_fl & kPktIsPresence)
        {
            uint16_t pc = 0;
            if (!r.u16(pc))
                return false;
            for (uint16_t i = 0; i < pc; ++i)
            {
                int32_t pu = 0;
                if (!r.i32(pu))
                    return false;
                if (pu > 0)
                {
                    if (pending_despawns_.count(pu) != 0)
                        continue;
                    if (host_ms > 0)
                    {
                        auto dit = despawn_host_ms_.find(pu);
                        if (dit != despawn_host_ms_.end() && host_ms <= dit->second)
                            continue;
                    }
                    pending_presence_.insert(pu);
                    any_applied = true;
                }
            }
        }

        if (pkt_fl & kPktHasExtra)
        {
            while (r.rem() > 0)
            {
                uint8_t sec = 0;
                if (!r.u8(sec))
                    return false;
                if (sec == kSecEnd)
                    break;
                if (sec == kSecMontage)
                {
                    MontageRec mr;
                    uint8_t kf = 0, nxc = 0;
                    if (!r.i32(mr.uid) || !r.u8(kf) || !r.i32(mr.seq) || !r.i32(mr.pos_ms) || !r.i16(mr.rate_milli) ||
                        !r.u16(mr.path_id) || !r.u8(nxc))
                        return false;
                    mr.kind = kf & 3u;
                    mr.has_rate = (kf & 0x80u) != 0;
                    mr.loop_hold = (kf & 0x20u) != 0;
                    mr.nx.resize(nxc);
                    for (uint8_t q = 0; q < nxc; ++q)
                        if (!r.i8(mr.nx[q]))
                            return false;
                    if (const std::string *sv = str_tab.lookup(mr.path_id))
                    {
                        mr.path = *sv;
                        if (!mr.path.empty())
                        {
                            if (over_cap(pending_montages_.size()))
                                return false;
                            pending_montages_.push_back(std::move(mr));
                            any_applied = true;
                        }
                    }
                    else if (mr.path_id != 0)
                    {
                        // Only a T_STR drains this queue, and it can stay starved for seconds under loss. A montage is
                        // a moment of animation, so the oldest waiting one is dropped (and counted) rather than
                        // refusing the datagram and losing the weapon, look and lost-uid sections that follow it.
                        if (pending_mon_ids_.size() >= kMaxExtraVecCap)
                        {
                            pending_mon_ids_.erase(pending_mon_ids_.begin());
                            ++mon_dropped_;
                        }
                        pending_mon_ids_.push_back(std::move(mr));
                    }
                }
                else if (sec == kSecWeapon)
                {
                    WeaponRec wr;
                    if (!r.i32(wr.uid) || !r.u16(wr.sid_id))
                        return false;
                    if (wr.sid_id == 0)
                    {
                        if (over_cap(pending_weapons_.size()))
                            return false;
                        wr.sid.clear();
                        pending_weapons_.push_back(std::move(wr));
                        any_applied = true;
                    }
                    else if (const std::string *sv = str_tab.lookup(wr.sid_id))
                    {
                        if (over_cap(pending_weapons_.size()))
                            return false;
                        wr.sid = *sv;
                        pending_weapons_.push_back(std::move(wr));
                        any_applied = true;
                    }
                    else
                    {
                        if (pending_wpn_ids_.count(wr.uid) == 0 && over_cap(pending_wpn_ids_.size()))
                            return false;
                        pending_wpn_ids_[wr.uid] = wr.sid_id;
                    }
                }
                else if (sec == kSecBullet)
                {
                    BulletRec br;
                    if (!r.i32(br.uid) || !r.i32(br.seq) || !r.u16(br.age_ms) || !r.i32(br.sx) || !r.i32(br.sy) ||
                        !r.i32(br.sz) || !r.i16(br.f) || !r.u8(br.n) || br.n < 1 || br.n > 12)
                        return false;
                    for (int q = 0; q < 3 * br.n; ++q)
                        if (!r.i32(br.d[(size_t)q]))
                            return false;
                    if (over_cap(pending_bullets_.size()))
                        return false;
                    pending_bullets_.push_back(br);
                    any_applied = true;
                }
                else if (sec == kSecCover)
                {
                    CoverRec cr;
                    if (!r.i32(cr.uid) || !r.i16(cr.pp) || !r.i16(cr.pv) || !r.bytes(cr.raw.data(), 160))
                        return false;
                    if (over_cap(pending_covers_.size()))
                        return false;
                    pending_covers_.push_back(cr);
                    any_applied = true;
                }
                else if (sec == kSecLook)
                {
                    LookRec lr;
                    if (!r.i32(lr.uid) || !r.u16(lr.look_id))
                        return false;
                    if (const std::string *sv = str_tab.lookup(lr.look_id))
                    {
                        if (!sv->empty())
                        {
                            if (over_cap(pending_looks_.size()))
                                return false;
                            lr.look = *sv;
                            pending_looks_.push_back(std::move(lr));
                            any_applied = true;
                        }
                    }
                    else if (lr.look_id != 0)
                    {
                        if (pending_look_ids_.count(lr.uid) == 0 && over_cap(pending_look_ids_.size()))
                            return false;
                        pending_look_ids_[lr.uid] = lr.look_id;
                    }
                }
                else if (sec == kSecNu)
                {
                    uint16_t cnt = 0;
                    if (!r.u16(cnt) || over_cap(pending_nu_.size(), cnt))
                        return false;
                    for (uint16_t q = 0; q < cnt; ++q)
                    {
                        NuRec nr;
                        uint8_t hq = 0;
                        if (!r.i32(nr.uid) || !r.u8(hq))
                            return false;
                        nr.has_qg = (hq != 0);
                        if (nr.has_qg && !r.bytes(nr.qg.data(), 16))
                            return false;
                        pending_nu_.push_back(nr);
                        any_applied = true;
                    }
                }
                else if (sec == kSecLost)
                {
                    uint16_t cnt = 0;
                    if (!r.u16(cnt) || over_cap(pending_lost_.size(), cnt))
                        return false;
                    for (uint16_t q = 0; q < cnt; ++q)
                    {
                        int32_t lu = 0;
                        if (!r.i32(lu))
                            return false;
                        pending_lost_.push_back(lu);
                        any_applied = true;
                    }
                }
                else if (sec == kSecHitReact)
                {
                    HitReactRec hr;
                    if (!r.i32(hr.uid) || !r.u16(hr.seq) || !r.u8(hr.part) || !r.i16(hr.dir_cdeg) || !r.i16(hr.v_cdeg))
                        return false;
                    if (hr.uid != 0 && hr.seq != 0)
                    {
                        if (over_cap(pending_hits_.size()))
                            return false;
                        pending_hits_.push_back(hr);
                        any_applied = true;
                    }
                }
                else
                {
                    return false;
                }
            }
        }
        return true;
    }

  public:
    // Non-destructive render of currently accumulated pending deltas.
    bool render_tags(std::string &nn_tag, std::string &nl_tag) const
    {
        nn_tag.clear();
        nl_tag.clear();
        if (!dirty_)
            return false;
        BinDeltaBatch batch;
        build_batch_copy(batch);
        return batch.render(nn_tag, nl_tag);
    }

    // Extract accumulated pending deltas into a standalone batch and clear pending queues.
    bool extract_batch(BinDeltaBatch &out)
    {
        out.clear();
        if (!dirty_)
            return false;
        out.dirty = true;
        out.host_ms = pending_host_ms_ > 0 ? pending_host_ms_ : last_host_ms_;
        out.has_radius = has_radius_;
        out.host_r = host_r_;
        out.hp_scale = hp_scale_;
        for (int32_t u : dirty_uids_)
        {
            auto it = baselines_.find(u);
            if (it != baselines_.end())
                out.dirty_rows.emplace(u, it->second);
        }
        out.despawns = std::move(pending_despawns_);
        for (int32_t pu : pending_presence_)
        {
            if (out.despawns.count(pu) != 0)
                continue;
            auto bit = baselines_.find(pu);
            if (bit != baselines_.end())
            {
                out.presence[pu] = static_cast<int8_t>(bit->second.tier & 3u);
                uint8_t pf = static_cast<uint8_t>((bit->second.sleeping ? 1u : 0u) | (bit->second.settled ? 2u : 0u));
                if (pf)
                    out.pres_flags[pu] = pf;
            }
            else
            {
                out.presence[pu] = int8_t{-1};
            }
        }
        out.montages = std::move(pending_montages_);
        out.weapons = std::move(pending_weapons_);
        out.bullets = std::move(pending_bullets_);
        out.covers = std::move(pending_covers_);
        out.looks = std::move(pending_looks_);
        out.nu = std::move(pending_nu_);
        out.lost = std::move(pending_lost_);
        out.hits = std::move(pending_hits_);
        clear_pending();
        return true;
    }

    // Render and consume accumulated pending deltas (clears pending queues so consumed events never re-emit).
    bool take_rendered_tags(std::string &nn_tag, std::string &nl_tag)
    {
        nn_tag.clear();
        nl_tag.clear();
        if (!dirty_)
            return false;
        BinDeltaBatch batch;
        if (!extract_batch(batch))
            return false;
        return batch.render(nn_tag, nl_tag);
    }

  private:
    void build_batch_copy(BinDeltaBatch &out) const
    {
        out.clear();
        if (!dirty_)
            return;
        out.dirty = true;
        out.host_ms = pending_host_ms_ > 0 ? pending_host_ms_ : last_host_ms_;
        out.has_radius = has_radius_;
        out.host_r = host_r_;
        out.hp_scale = hp_scale_;
        for (int32_t u : dirty_uids_)
        {
            auto it = baselines_.find(u);
            if (it != baselines_.end())
                out.dirty_rows.emplace(u, it->second);
        }
        out.despawns = pending_despawns_;
        for (int32_t pu : pending_presence_)
        {
            if (out.despawns.count(pu) != 0)
                continue;
            auto bit = baselines_.find(pu);
            if (bit != baselines_.end())
            {
                out.presence[pu] = static_cast<int8_t>(bit->second.tier & 3u);
                uint8_t pf = static_cast<uint8_t>((bit->second.sleeping ? 1u : 0u) | (bit->second.settled ? 2u : 0u));
                if (pf)
                    out.pres_flags[pu] = pf;
            }
            else
            {
                out.presence[pu] = int8_t{-1};
            }
        }
        out.montages = pending_montages_;
        out.weapons = pending_weapons_;
        out.bullets = pending_bullets_;
        out.covers = pending_covers_;
        out.looks = pending_looks_;
        out.nu = pending_nu_;
        out.lost = pending_lost_;
        out.hits = pending_hits_;
    }

    std::array<uint32_t, 3> lane_seq_{};
    std::array<bool, 3> has_lane_seq_{};
    std::unordered_map<int32_t, NpcState> baselines_;
    std::unordered_map<int32_t, int64_t> despawn_host_ms_;
    std::unordered_set<int32_t> dirty_uids_;
    std::unordered_set<int32_t> pending_despawns_;
    std::unordered_set<int32_t> pending_presence_;
    std::vector<MontageRec> pending_montages_;
    std::vector<WeaponRec> pending_weapons_;
    std::vector<BulletRec> pending_bullets_;
    std::vector<CoverRec> pending_covers_;
    std::vector<LookRec> pending_looks_;
    std::vector<NuRec> pending_nu_;
    std::vector<int32_t> pending_lost_;
    std::vector<HitReactRec> pending_hits_;
    std::unordered_map<int32_t, uint16_t> pending_sid_ids_;
    std::unordered_map<int32_t, uint16_t> pending_nm_ids_;
    std::unordered_map<int32_t, uint16_t> pending_nsid_ids_;
    std::unordered_map<int32_t, uint16_t> pending_look_ids_;
    std::unordered_map<int32_t, uint16_t> pending_wpn_ids_;
    std::vector<MontageRec> pending_mon_ids_;
    bool resolve_deferred_ = false; // a resolvable record was left in its pending_*_ids_ map because its queue was full
    uint64_t mon_dropped_ = 0;
    Reject reject_ = Reject::none;
    int64_t last_host_ms_ = 0;
    int64_t pending_host_ms_ = 0;
    double host_r_ = 0.0;
    bool has_radius_ = false;
    int hp_scale_ = 100;
    bool has_any_ = false;
    bool dirty_ = false;
};

// ============================================================================
// Wire Priority Lane Scheduler (P0 Fast Lane / P1 Medium / P2 Bulk + Anti-Starvation)
// ============================================================================

class LaneScheduler
{
  public:
    size_t max_q_p1 = 32;
    size_t max_q_p2 = 64;
    double p2_starve_s = 0.20;         // guarantee P2 gets at least 1 datagram every 200 ms
    size_t p2_min_bps = 4096;          // minimum 4 KB/s trickle reserved for P2
    size_t default_tick_budget = 6144; // ~180 KB/s per-recipient ceiling per 33 ms tick
    size_t rate_bps = 256 * 1024;      // 256 KB/s P1+P2 steady rate when token_bucket is enabled
    size_t max_burst_b = 16 * 1024;    // 16 KB token-bucket burst ceiling
    bool token_bucket = false;         // true in Hub::Conn and 1v1 Net::Impl; false preserves tick_budget unit tests
    float quality_min = -1.0f;         // SDR link quality [0..1]; >0 && <0.90 halves steady rate

    struct Stats
    {
        uint64_t p0_tx = 0, p1_tx = 0, p2_tx = 0;
        uint64_t p0_bytes = 0, p1_bytes = 0, p2_bytes = 0;
        uint64_t p2_starve_saves = 0;
        uint64_t p1_drop = 0, p2_drop = 0;
    };

    Stats stats;

    void reset()
    {
        for (auto &q : q_)
            q.clear();
        last_p2_at_ = -1e9;
        sec_win_at_ = -1e9;
        p2_bytes_in_sec_ = 0;
        last_refill_at_ = -1.0;
        tokens_ = static_cast<double>(max_burst_b);
    }

    double available_tokens(double now) const
    {
        if (!token_bucket)
            return static_cast<double>(default_tick_budget);
        if (last_refill_at_ < 0.0)
            return static_cast<double>(max_burst_b);
        double dt = std::clamp(now - last_refill_at_, 0.0, 1.0);
        double eff_rate = static_cast<double>(rate_bps);
        if (quality_min > 0.0f && quality_min < 0.90f)
            eff_rate *= 0.5;
        return std::min<double>(static_cast<double>(max_burst_b), tokens_ + dt * eff_rate);
    }

    void push(uint8_t lane, std::string dg)
    {
        if (lane >= 3)
            lane = kLaneP2;
        if (lane == kLaneP1 && q_[1].size() >= max_q_p1)
        {
            q_[1].pop_front();
            ++stats.p1_drop;
        }
        else if (lane == kLaneP2 && q_[2].size() >= max_q_p2)
        {
            q_[2].pop_front();
            ++stats.p2_drop;
        }
        q_[lane].push_back(std::move(dg));
    }

    bool empty() const
    {
        return q_[0].empty() && q_[1].empty() && q_[2].empty();
    }

    size_t queued(uint8_t lane) const
    {
        return lane < 3 ? q_[lane].size() : 0;
    }

    template <class EmitFn> size_t drain(double now, size_t tick_budget, EmitFn &&emit)
    {
        if (sec_win_at_ < 0.0 || now - sec_win_at_ >= 1.0)
        {
            sec_win_at_ = now;
            p2_bytes_in_sec_ = 0;
        }
        if (token_bucket)
        {
            if (last_refill_at_ < 0.0)
            {
                last_refill_at_ = now;
                tokens_ = static_cast<double>(max_burst_b);
            }
            else
            {
                double dt = std::clamp(now - last_refill_at_, 0.0, 1.0);
                last_refill_at_ = now;
                double eff_rate = static_cast<double>(rate_bps);
                if (quality_min > 0.0f && quality_min < 0.90f)
                    eff_rate *= 0.5;
                tokens_ = std::min<double>(static_cast<double>(max_burst_b), tokens_ + dt * eff_rate);
            }
        }
        size_t sent_bytes = 0;
        auto has_budget = [&](size_t next_sz) -> bool {
            if (!token_bucket)
                return sent_bytes < tick_budget;
            return tokens_ >= std::min<double>(static_cast<double>(next_sz), static_cast<double>(max_burst_b));
        };
        auto spend_tokens = [&](size_t sz) {
            if (token_bucket)
                tokens_ = std::max(0.0, tokens_ - static_cast<double>(sz));
        };

        // 1. P0 Fast Lane ALWAYS drains completely first (never stalled by P1/P2)
        while (!q_[0].empty())
        {
            std::string dg = std::move(q_[0].front());
            q_[0].pop_front();
            size_t sz = dg.size();
            emit(dg, kLaneP0);
            sent_bytes += sz;
            spend_tokens(sz);
            ++stats.p0_tx;
            stats.p0_bytes += sz;
        }

        // 2. Anti-starvation reserve for P2: guarantee minimum trickle even if P0/P1 used budget
        if (!q_[2].empty() && (last_p2_at_ < 0.0 || now - last_p2_at_ >= p2_starve_s || p2_bytes_in_sec_ < p2_min_bps))
        {
            std::string dg = std::move(q_[2].front());
            q_[2].pop_front();
            size_t sz = dg.size();
            const bool over_cap = token_bucket ? !has_budget(sz) : (sent_bytes >= tick_budget);
            emit(dg, kLaneP2);
            sent_bytes += sz;
            spend_tokens(sz);
            p2_bytes_in_sec_ += sz;
            last_p2_at_ = now;
            ++stats.p2_tx;
            stats.p2_bytes += sz;
            if (over_cap || (!token_bucket && sent_bytes >= tick_budget))
                ++stats.p2_starve_saves;
        }

        // 3. Drain P1 within remaining budget
        while (!q_[1].empty() && has_budget(q_[1].front().size()))
        {
            std::string dg = std::move(q_[1].front());
            q_[1].pop_front();
            size_t sz = dg.size();
            emit(dg, kLaneP1);
            sent_bytes += sz;
            spend_tokens(sz);
            ++stats.p1_tx;
            stats.p1_bytes += sz;
        }

        // 4. Drain P2 within remaining budget
        while (!q_[2].empty() && has_budget(q_[2].front().size()))
        {
            std::string dg = std::move(q_[2].front());
            q_[2].pop_front();
            size_t sz = dg.size();
            emit(dg, kLaneP2);
            sent_bytes += sz;
            spend_tokens(sz);
            p2_bytes_in_sec_ += sz;
            last_p2_at_ = now;
            ++stats.p2_tx;
            stats.p2_bytes += sz;
        }
        return sent_bytes;
    }

  private:
    std::array<std::deque<std::string>, 3> q_;
    double last_p2_at_ = -1e9;
    double sec_win_at_ = -1e9;
    size_t p2_bytes_in_sec_ = 0;
    double last_refill_at_ = -1.0;
    double tokens_ = 0.0;
};

// Diagnostics helper defined in s2r_bin.cpp
std::string format_bin_stats(const RecipientEncoder::Stats &es, const LaneScheduler::Stats &ls, size_t str_count);

} // namespace s2r::bin
