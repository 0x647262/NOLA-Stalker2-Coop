#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include "nola_fnv.h"

namespace x0::modsub
{
constexpr size_t kMaxEntryBytes = 8 * 1024;
constexpr size_t kMaxTotalModBytes = 24 * 1024;
constexpr size_t kVaultMaxBytes = 100000;
constexpr size_t kMaxEntries = 32;
// Binary TLV envelope (zstd, on disk / SaveXfer, never UDP text) is not bound by the legacy text caps above.
constexpr size_t kBinMaxEntryBytes = 1024 * 1024;
constexpr size_t kBinMaxTotalModBytes = 2 * 1024 * 1024;

struct Entry
{
    std::string class_path;
    std::string fmt;
    std::string b64_data;
};

struct AppendResult
{
    size_t appended = 0;
    size_t dropped_invalid = 0;
    size_t dropped_cap = 0;
    size_t mod_bytes = 0;
};

inline bool b64url_char_ok(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

inline std::string b64url_encode(const uint8_t *data, size_t len)
{
    static constexpr char kTab[65] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    if (!data || len == 0)
        return {};
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= len)
    {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | (uint32_t)data[i + 2];
        out.push_back(kTab[(v >> 18) & 0x3F]);
        out.push_back(kTab[(v >> 12) & 0x3F]);
        out.push_back(kTab[(v >> 6) & 0x3F]);
        out.push_back(kTab[v & 0x3F]);
        i += 3;
    }
    size_t rem = len - i;
    if (rem == 1)
    {
        uint32_t v = (uint32_t)data[i] << 16;
        out.push_back(kTab[(v >> 18) & 0x3F]);
        out.push_back(kTab[(v >> 12) & 0x3F]);
    }
    else if (rem == 2)
    {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8);
        out.push_back(kTab[(v >> 18) & 0x3F]);
        out.push_back(kTab[(v >> 12) & 0x3F]);
        out.push_back(kTab[(v >> 6) & 0x3F]);
    }
    return out;
}

inline int b64url_val(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return 26 + (c - 'a');
    if (c >= '0' && c <= '9')
        return 52 + (c - '0');
    if (c == '-')
        return 62;
    if (c == '_')
        return 63;
    return -1;
}

inline bool b64url_decode(std::string_view s, std::vector<uint8_t> &out)
{
    out.clear();
    if (s.empty())
        return true;
    if ((s.size() & 3u) == 1u)
        return false;
    out.reserve((s.size() / 4) * 3 + 2);
    size_t i = 0;
    while (i + 4 <= s.size())
    {
        int v0 = b64url_val(s[i]);
        int v1 = b64url_val(s[i + 1]);
        int v2 = b64url_val(s[i + 2]);
        int v3 = b64url_val(s[i + 3]);
        if ((v0 | v1 | v2 | v3) < 0)
        {
            out.clear();
            return false;
        }
        uint32_t v = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) | ((uint32_t)v2 << 6) | (uint32_t)v3;
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        i += 4;
    }
    size_t rem = s.size() - i;
    if (rem == 2)
    {
        int v0 = b64url_val(s[i]);
        int v1 = b64url_val(s[i + 1]);
        if ((v0 | v1) < 0 || (v1 & 0x0F) != 0)
        {
            out.clear();
            return false;
        }
        out.push_back(static_cast<uint8_t>(((uint32_t)v0 << 2) | ((uint32_t)v1 >> 4)));
    }
    else if (rem == 3)
    {
        int v0 = b64url_val(s[i]);
        int v1 = b64url_val(s[i + 1]);
        int v2 = b64url_val(s[i + 2]);
        if ((v0 | v1 | v2) < 0 || (v2 & 0x03) != 0)
        {
            out.clear();
            return false;
        }
        uint32_t v = ((uint32_t)v0 << 12) | ((uint32_t)v1 << 6) | (uint32_t)v2;
        out.push_back(static_cast<uint8_t>((v >> 10) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 2) & 0xFF));
    }
    return true;
}

inline bool class_path_valid(std::string_view p)
{
    if (p.empty() || p.size() > 512)
        return false;
    for (unsigned char c : p)
    {
        if (c < 0x20 || c == ';' || c == '|')
            return false;
    }
    return true;
}

inline std::string ascii_lower(std::string_view s)
{
    std::string r;
    r.reserve(s.size());
    for (unsigned char c : s)
        r.push_back(static_cast<char>(std::tolower(c)));
    return r;
}

inline std::vector<std::string> parse_deny_list(std::string_view csv)
{
    std::vector<std::string> out;
    size_t p = 0;
    while (p <= csv.size())
    {
        size_t e = csv.find(',', p);
        std::string_view tok = (e == std::string_view::npos) ? csv.substr(p) : csv.substr(p, e - p);
        while (!tok.empty() && static_cast<unsigned char>(tok.front()) <= 0x20)
            tok.remove_prefix(1);
        while (!tok.empty() && static_cast<unsigned char>(tok.back()) <= 0x20)
            tok.remove_suffix(1);
        if (!tok.empty())
        {
            bool bad = false;
            for (unsigned char c : tok)
            {
                if (c <= 0x20 || c == '/' || c == ';' || c == '\\')
                {
                    bad = true;
                    break;
                }
            }
            if (!bad)
                out.push_back(ascii_lower(tok));
        }
        if (e == std::string_view::npos)
            break;
        p = e + 1;
    }
    return out;
}

inline bool is_denied(std::string_view class_path, const std::vector<std::string> &deny_tokens)
{
    if (class_path.empty() || deny_tokens.empty())
        return false;
    std::string low = ascii_lower(class_path);
    for (const auto &tok : deny_tokens)
    {
        if (!tok.empty() && low.find(tok) != std::string::npos)
            return true;
    }
    return false;
}

inline bool is_denied_csv(std::string_view class_path, std::string_view csv)
{
    return is_denied(class_path, parse_deny_list(csv));
}

inline AppendResult append_mod_entries(std::string &payload, const std::vector<Entry> &entries,
                                       std::vector<std::string> *dropped_paths = nullptr, bool binary = false)
{
    AppendResult res;
    const size_t entryCap = binary ? kBinMaxEntryBytes : kMaxEntryBytes;
    const size_t budget = binary ? kBinMaxTotalModBytes
                          : payload.size() >= kVaultMaxBytes
                              ? 0
                              : std::min(kMaxTotalModBytes, kVaultMaxBytes - payload.size());
    for (const auto &e : entries)
    {
        if (!class_path_valid(e.class_path) || e.fmt != "bin" || e.b64_data.empty())
        {
            ++res.dropped_invalid;
            continue;
        }
        bool b64ok = true;
        for (char c : e.b64_data)
        {
            if (!b64url_char_ok(c))
            {
                b64ok = false;
                break;
            }
        }
        if (!b64ok)
        {
            ++res.dropped_invalid;
            continue;
        }
        std::string rec;
        rec.reserve(4 + e.class_path.size() + 1 + e.fmt.size() + 1 + e.b64_data.size());
        rec += ";M|";
        rec += e.class_path;
        rec += '|';
        rec += e.fmt;
        rec += '|';
        rec += e.b64_data;
        if (res.appended >= kMaxEntries || rec.size() > entryCap || res.mod_bytes + rec.size() > budget)
        {
            ++res.dropped_cap;
            if (dropped_paths)
                dropped_paths->push_back(e.class_path);
            continue;
        }
        payload += rec;
        res.mod_bytes += rec.size();
        ++res.appended;
    }
    return res;
}

inline bool parse_mod_record(const std::vector<std::string> &fields, Entry &out, bool binary = false)
{
    if (fields.size() < 4 || fields[0] != "M")
        return false;
    if (!class_path_valid(fields[1]) || fields[2] != "bin" || fields[3].empty())
        return false;
    if (fields[3].size() > (binary ? kBinMaxEntryBytes : kMaxEntryBytes))
        return false;
    for (char c : fields[3])
        if (!b64url_char_ok(c))
            return false;
    out.class_path = fields[1];
    out.fmt = fields[2];
    out.b64_data = fields[3];
    return true;
}

inline bool parse_v1_mod_entries(std::string_view payload, std::vector<Entry> &out)
{
    out.clear();
    if (payload.empty())
        return false;
    size_t p = 0;
    bool first = true;
    while (p <= payload.size())
    {
        size_t e = payload.find(';', p);
        std::string_view rec = (e == std::string_view::npos) ? payload.substr(p) : payload.substr(p, e - p);
        if (first)
        {
            first = false;
            if (rec.rfind("V1|", 0) != 0)
                return false;
        }
        else if (!rec.empty())
        {
            std::vector<std::string> f;
            size_t fp = 0;
            while (fp <= rec.size())
            {
                size_t fe = rec.find('|', fp);
                if (fe == std::string_view::npos)
                {
                    f.emplace_back(rec.substr(fp));
                    break;
                }
                f.emplace_back(rec.substr(fp, fe - fp));
                fp = fe + 1;
            }
            if (f.size() >= 4 && f[0] == "M")
            {
                Entry ent;
                if (out.size() < kMaxEntries && parse_mod_record(f, ent))
                    out.push_back(std::move(ent));
            }
        }
        if (e == std::string_view::npos)
            break;
        p = e + 1;
    }
    return !first;
}

inline bool should_schedule_archive(bool apply_ok)
{
    return apply_ok;
}

// FNV-1a over the decoded blob. The restore check compares sizes and hashes, never base64 text.
inline uint64_t blob_hash(const uint8_t *data, size_t n)
{
    return nola::fnv::hash_bytes(data, n, nola::fnv::kTruncBasis);
}

struct BlobId
{
    size_t bytes = 0; // 0 = absent, empty or undecodable
    uint64_t hash = 0;

    bool operator==(const BlobId &o) const
    {
        return bytes == o.bytes && hash == o.hash;
    }
};

inline BlobId entry_blob_id(const Entry &e)
{
    std::vector<uint8_t> raw;
    if (!b64url_decode(e.b64_data, raw) || raw.empty())
        return {};
    return {raw.size(), blob_hash(raw.data(), raw.size())};
}

// Tracks one restore of per-player subsystem state until a capture taken afterwards shows the same bytes. A
// Blueprint may need a moment after its load event (its save event returns nothing meanwhile) and may reset a
// value the load set, so the restore is only believed once the live capture matches the restored blob per class.
//
// While active, the restored record stands in for the live state in every capture (overlay): a default-state blob
// taken in the first seconds after the restore must never reach the host in place of the record. One mismatch
// retries the load once (the caller supplies `ready`: pawn and world are up); a second one ends in a warning.
class RestoreVerify
{
  public:
    static constexpr double kSampleFromS = 1.0; // first capture after a load attempt
    static constexpr double kSampleToS = 4.0;   // a class still differing here is a mismatch
    static constexpr double kSampleGapS = 0.25;
    static constexpr double kGateMaxS = 30.0; // hard stop, e.g. the pawn never becomes ready

    enum class Act : uint8_t
    {
        none,
        verified, // every class matches
        retry,    // verdict = lines(); reload retry_entries() now
        warn,     // second mismatch: tell the player
        giveup,   // gate ran out before a verdict
    };

    struct Line
    {
        std::string class_path;
        BlobId want;
        BlobId got;
        bool ok = false;
    };

    void reset()
    {
        *this = RestoreVerify();
    }

    // `record` = the entries a load was just attempted for. Replaces any earlier tracking.
    void begin(const std::vector<Entry> &record, double now)
    {
        reset();
        for (const auto &e : record)
        {
            const BlobId id = entry_blob_id(e);
            if (id.bytes != 0)
                wants_.push_back({e, id});
        }
        if (wants_.empty())
            return;
        phase_ = Phase::sampling;
        attempt_ = 1;
        beganAt_ = attemptAt_ = now;
    }

    bool active() const
    {
        return phase_ != Phase::idle;
    }

    int attempt() const
    {
        return attempt_;
    }

    // Capture result presented to uploads: the record wins per class while the restore is unverified.
    void overlay(std::vector<Entry> &out) const
    {
        if (!active())
            return;
        for (const auto &w : wants_)
        {
            auto it = std::find_if(out.begin(), out.end(),
                                   [&](const Entry &e) { return e.class_path == w.entry.class_path; });
            if (it != out.end())
                *it = w.entry;
            else
                out.push_back(w.entry);
        }
    }

    bool sample_due(double now) const
    {
        return active() && now - attemptAt_ >= kSampleFromS && now - lastSampleAt_ >= kSampleGapS;
    }

    // `live` = a fresh capture of the live subsystems (not overlaid).
    Act step(double now, const std::vector<Entry> &live, bool ready)
    {
        if (!active())
            return Act::none;
        if (now - beganAt_ >= kGateMaxS)
        {
            phase_ = Phase::idle;
            return Act::giveup;
        }
        if (phase_ == Phase::retry_wait)
        {
            if (!ready)
                return Act::none;
            beginAttempt(2, now);
            return Act::retry;
        }
        lastSampleAt_ = now;
        std::vector<Line> lines;
        bool all = true;
        for (const auto &w : wants_)
        {
            Line l;
            l.class_path = w.entry.class_path;
            l.want = w.id;
            auto it = std::find_if(live.begin(), live.end(),
                                   [&](const Entry &e) { return e.class_path == w.entry.class_path; });
            if (it != live.end())
                l.got = entry_blob_id(*it);
            l.ok = l.got == l.want;
            all = all && l.ok;
            lines.push_back(std::move(l));
        }
        if (all)
        {
            verdict_ = std::move(lines);
            phase_ = Phase::idle;
            return Act::verified;
        }
        if (now - attemptAt_ < kSampleToS)
            return Act::none; // the Blueprint may still be settling
        verdict_ = std::move(lines);
        if (attempt_ >= 2)
        {
            phase_ = Phase::idle;
            return Act::warn;
        }
        if (!ready)
        {
            phase_ = Phase::retry_wait;
            return Act::none;
        }
        beginAttempt(2, now);
        return Act::retry;
    }

    // Per-class verdict behind the last non-none step().
    const std::vector<Line> &lines() const
    {
        return verdict_;
    }

    // The entries the verdict found wrong; what a retry loads again.
    std::vector<Entry> retry_entries() const
    {
        std::vector<Entry> out;
        for (const auto &l : verdict_)
        {
            if (l.ok)
                continue;
            for (const auto &w : wants_)
                if (w.entry.class_path == l.class_path)
                    out.push_back(w.entry);
        }
        return out;
    }

  private:
    enum class Phase : uint8_t
    {
        idle,
        sampling,
        retry_wait,
    };
    struct Want
    {
        Entry entry;
        BlobId id;
    };

    void beginAttempt(int n, double now)
    {
        attempt_ = n;
        attemptAt_ = now;
        lastSampleAt_ = -1e9;
        phase_ = Phase::sampling;
    }

    Phase phase_ = Phase::idle;
    int attempt_ = 0;
    double beganAt_ = 0;
    double attemptAt_ = 0;
    double lastSampleAt_ = -1e9;
    std::vector<Want> wants_;
    std::vector<Line> verdict_;
};

// ---- Host copies of per-player state -------------------------------------------------------------------------

// The host's save carries its own blob for every per-player subsystem. A joining client that loads that save holds
// the host's copy until its own is restored; these types let the client tell the two apart.

// Wire key of a subsystem class: 16 lowercase hex digits of FNV-1a over the lowercased class path.
inline std::string class_key(std::string_view class_path)
{
    static constexpr char kHex[] = "0123456789abcdef";
    const uint64_t h = nola::fnv::hash(ascii_lower(class_path));
    std::string out(16, '0');
    for (int i = 0; i < 16; ++i)
        out[static_cast<size_t>(i)] = kHex[(h >> (60 - 4 * i)) & 0xF];
    return out;
}

// Distinct blob hashes remembered per class, newest first. The host may change its own data after the save a
// client loaded was written, so the copy a client can end up with is not always the host's current one.
inline constexpr size_t kHostHashKeep = 4;

// Wire value of one class: 1..kHostHashKeep little-endian u64 hashes, newest first. Older builds never see it.
inline std::string encode_host_hashes(const std::vector<uint64_t> &hashes)
{
    std::string out;
    const size_t n = std::min(hashes.size(), kHostHashKeep);
    out.reserve(n * 8);
    for (size_t i = 0; i < n; ++i)
        for (int b = 0; b < 8; ++b)
            out.push_back(static_cast<char>((hashes[i] >> (8 * b)) & 0xFF));
    return out;
}

inline bool decode_host_hashes(std::string_view v, std::vector<uint64_t> &out)
{
    out.clear();
    if (v.empty() || v.size() % 8 != 0 || v.size() / 8 > kHostHashKeep)
        return false;
    for (size_t i = 0; i < v.size(); i += 8)
    {
        uint64_t h = 0;
        for (int b = 0; b < 8; ++b)
            h |= static_cast<uint64_t>(static_cast<uint8_t>(v[i + static_cast<size_t>(b)])) << (8 * b);
        if (h == 0)
        {
            out.clear();
            return false;
        }
        out.push_back(h);
    }
    return true;
}

// Answer to "is this blob the host's copy?". `unknown` = the host has not reported that class (yet).
enum class HostCmp : int8_t
{
    unknown = -1,
    other = 0,
    same = 1,
};

class HostHashes
{
  public:
    // Host side: records the newest hash of a class. True when it differs from the previous newest one.
    bool note(const std::string &key, uint64_t hash)
    {
        if (hash == 0)
            return false;
        auto &v = map_[key];
        if (!v.empty() && v.front() == hash)
            return false;
        v.erase(std::remove(v.begin(), v.end(), hash), v.end());
        v.insert(v.begin(), hash);
        if (v.size() > kHostHashKeep)
            v.resize(kHostHashKeep);
        return true;
    }

    // Client side: the host's list for a class replaces what was held.
    void set(const std::string &key, std::vector<uint64_t> hashes)
    {
        map_[key] = std::move(hashes);
    }

    HostCmp compare(const std::string &key, uint64_t hash) const
    {
        auto it = map_.find(key);
        if (it == map_.end() || it->second.empty())
            return HostCmp::unknown;
        return std::find(it->second.begin(), it->second.end(), hash) != it->second.end() ? HostCmp::same
                                                                                         : HostCmp::other;
    }

    const std::map<std::string, std::vector<uint64_t>> &all() const
    {
        return map_;
    }

    void clear()
    {
        map_.clear();
    }

  private:
    std::map<std::string, std::vector<uint64_t>> map_;
};

// ---- Diagnostics ---------------------------------------------------------------------------------------------

// Opens for a few minutes after the load guard disarms and rations the trace lines: each key gets a short burst,
// then at most one line per kGapS, carrying the number of lines held back since the previous one.
class TraceGate
{
  public:
    static constexpr double kWindowS = 240.0;
    static constexpr int kBurst = 8;
    static constexpr double kGapS = 10.0;
    static constexpr size_t kMaxKeys = 256;

    struct Verdict
    {
        bool emit = false;
        unsigned skipped = 0;
    };

    void open(double now)
    {
        *this = TraceGate();
        until_ = now + kWindowS;
        openedAt_ = now;
    }

    void close()
    {
        *this = TraceGate();
    }

    bool active(double now) const
    {
        return until_ > 0 && now < until_;
    }

    double age(double now) const
    {
        return now - openedAt_;
    }

    Verdict allow(double now, const std::string &key)
    {
        Verdict v;
        if (!active(now))
            return v;
        auto it = keys_.find(key);
        if (it == keys_.end())
        {
            if (keys_.size() >= kMaxKeys)
                return v;
            it = keys_.emplace(key, Key{}).first;
        }
        Key &k = it->second;
        if (k.count < kBurst)
        {
            ++k.count;
            k.lastAt = now;
            v.emit = true;
            return v;
        }
        if (now - k.lastAt >= kGapS)
        {
            k.lastAt = now;
            v.emit = true;
            v.skipped = k.skipped;
            k.skipped = 0;
            return v;
        }
        ++k.skipped;
        return v;
    }

    // True when the class's blob differs from the one seen at the previous call (or this is the first).
    bool blob_changed(const std::string &class_path, const BlobId &id)
    {
        auto it = last_.find(class_path);
        if (it != last_.end() && it->second == id)
            return false;
        if (it == last_.end() && last_.size() >= kMaxKeys)
            return false;
        last_[class_path] = id;
        return true;
    }

  private:
    struct Key
    {
        int count = 0;
        double lastAt = 0;
        unsigned skipped = 0;
    };
    double until_ = 0;
    double openedAt_ = 0;
    std::map<std::string, Key> keys_;
    std::map<std::string, BlobId> last_;
};

// One live subsystem blob as read: its identity and its raw bytes (never base64-encoded just to be compared).
struct LiveBlob
{
    std::string class_path;
    BlobId id;
    std::vector<uint8_t> raw;
};

// Which live blobs the game's own OnSaveDataLoaded produced, as opposed to NOLA's restore or the player's own
// changes. A load event marks the class; the first live blob that differs from the previous one within kSettleS of
// it (a Blueprint may take a moment to apply what it was handed) is the one the load set. A later change without a
// load event clears the mark, so the player editing a value back to the same bytes is not mistaken for the game.
class GameLoadTrack
{
  public:
    static constexpr double kSettleS = 10.0;
    static constexpr size_t kMaxClasses = 64;

    // The game's load event reached the class; `loaded` = hash of the bytes it was handed (0 = unknown).
    void on_game_load(const std::string &cls, uint64_t loaded, double now)
    {
        State *s = state(cls);
        if (!s)
            return;
        s->loadAt = now;
        s->loaded = loaded;
    }

    // NOLA's own restore of the class: whatever follows is not the game's.
    void on_nola_load(const std::string &cls)
    {
        State *s = state(cls);
        if (!s)
            return;
        s->loadAt = -1e9;
        s->loaded = 0;
        s->byGame = 0;
    }

    // A fresh read of the class's live blob.
    void on_live(const std::string &cls, uint64_t hash, double now)
    {
        State *s = state(cls);
        if (!s || hash == s->live)
            return;
        s->live = hash;
        if (now - s->loadAt <= kSettleS || (s->loaded != 0 && hash == s->loaded))
            s->byGame = hash; // late or not, these are exactly the bytes the game handed over
        else
        {
            s->byGame = 0;
            s->loaded = 0;
        }
    }

    bool by_game(std::string_view cls, uint64_t hash) const
    {
        auto it = map_.find(std::string(cls));
        return hash != 0 && it != map_.end() && (it->second.byGame == hash || it->second.loaded == hash);
    }

    void clear()
    {
        map_.clear();
    }

  private:
    struct State
    {
        double loadAt = -1e9;
        uint64_t loaded = 0;
        uint64_t live = 0;
        uint64_t byGame = 0;
    };

    State *state(const std::string &cls)
    {
        auto it = map_.find(cls);
        if (it == map_.end())
        {
            if (map_.size() >= kMaxClasses)
                return nullptr;
            it = map_.emplace(cls, State{}).first;
        }
        return &it->second;
    }

    std::map<std::string, State> map_;
};

// Keeps comparing the live blob of every restored class with what was restored for a few minutes. A blob that
// changes into the host's copy while the player's own differs is a late overwrite: the player's own is loaded
// again, a bounded number of times. Any other change is the player editing their data and becomes the blob a
// later reload would restore.
class LeakWatch
{
  public:
    static constexpr double kWindowS = 300.0;
    static constexpr double kFastUntilS = 60.0;
    static constexpr double kFastGapS = 3.0;
    static constexpr double kSlowGapS = 10.0;
    static constexpr double kSettleS = 4.0;        // after a reload: the Blueprint may still be settling
    static constexpr double kUnknownGraceS = 45.0; // waiting for the host to report a class
    static constexpr int kMaxRerestore = 3;

    enum class Act : uint8_t
    {
        rerestore, // load `good_entry` again
        gave_up,   // kMaxRerestore reloads did not hold: stop watching this class
    };

    struct Decision
    {
        Act act = Act::rerestore;
        std::string class_path;
        BlobId live;
        BlobId good;
        int attempt = 0;
        Entry good_entry;
    };

    using HostFn = std::function<HostCmp(std::string_view class_path, uint64_t hash)>;
    using GameFn = std::function<bool(std::string_view class_path, uint64_t hash)>;

    void reset()
    {
        *this = LeakWatch();
    }

    // `restored` = the entries a load was just attempted for. Replaces any earlier watch.
    void begin(const std::vector<Entry> &restored, double now)
    {
        reset();
        for (const auto &e : restored)
        {
            const BlobId id = entry_blob_id(e);
            if (id.bytes == 0)
                continue;
            Item it;
            it.cls = e.class_path;
            it.good = e;
            it.goodId = id;
            it.seen = id;
            items_.push_back(std::move(it));
        }
        if (!items_.empty())
            beganAt_ = lastSampleAt_ = now;
    }

    bool armed() const
    {
        return !items_.empty();
    }

    bool active(double now) const
    {
        return armed() && now - beganAt_ < kWindowS;
    }

    bool sample_due(double now) const
    {
        const double gap = now - beganAt_ < kFastUntilS ? kFastGapS : kSlowGapS;
        return active(now) && now - lastSampleAt_ >= gap;
    }

    // Classes still being compared.
    std::vector<std::string> classes() const
    {
        std::vector<std::string> out;
        for (const auto &it : items_)
            if (!it.done)
                out.push_back(it.cls);
        return out;
    }

    // `live` = a fresh read of at least the classes() subsystems. `game(cls, hash)` says whether the live blob with
    // that hash was set by the game's own load event; a change that did not come that way is the player's.
    std::vector<Decision> step(double now, const std::vector<LiveBlob> &live, const HostFn &host, const GameFn &game)
    {
        std::vector<Decision> out;
        lastSampleAt_ = now;
        for (auto &it : items_)
        {
            if (it.done || now < it.settleUntil)
                continue;
            auto lv = std::find_if(live.begin(), live.end(), [&](const LiveBlob &e) { return e.class_path == it.cls; });
            if (lv == live.end())
                continue;
            const BlobId id = lv->id;
            if (id.bytes == 0 || id == it.seen)
                continue;
            if (!game || !game(it.cls, id.hash))
            {
                accept(it, *lv);
                continue;
            }
            HostCmp h = host ? host(it.cls, id.hash) : HostCmp::unknown;
            if (h == HostCmp::unknown)
            {
                if (it.unknownSince < 0)
                    it.unknownSince = now;
                if (now - it.unknownSince < kUnknownGraceS)
                    continue; // judge once the host has reported the class
                h = HostCmp::other;
            }
            if (h == HostCmp::same && !(it.goodId == id))
            {
                it.unknownSince = -1;
                it.seen = id;
                Decision d;
                d.class_path = it.cls;
                d.live = id;
                d.good = it.goodId;
                if (it.retries >= kMaxRerestore)
                {
                    it.done = true;
                    d.act = Act::gave_up;
                    d.attempt = it.retries;
                }
                else
                {
                    ++it.retries;
                    it.settleUntil = now + kSettleS;
                    it.seen = it.goodId;
                    d.act = Act::rerestore;
                    d.attempt = it.retries;
                    d.good_entry = it.good;
                }
                out.push_back(std::move(d));
                continue;
            }
            accept(it, *lv);
        }
        return out;
    }

    // Uploads must carry the player's own data: an entry that is currently the host's copy of a class whose own
    // data differs is replaced by the player's own.
    void overlay(std::vector<Entry> &out, const HostFn &host, const GameFn &game) const
    {
        if (!host || !game)
            return;
        for (auto &e : out)
        {
            for (const auto &it : items_)
            {
                if (it.cls != e.class_path)
                    continue;
                const BlobId id = entry_blob_id(e);
                if (!(id == it.goodId) && game(it.cls, id.hash) && host(it.cls, id.hash) == HostCmp::same)
                    e = it.good;
                break;
            }
        }
    }

  private:
    struct Item;

    // The live blob is the player's own now: it is what a reload would restore.
    static void accept(Item &it, const LiveBlob &lv)
    {
        it.unknownSince = -1;
        it.seen = lv.id;
        it.good = Entry{lv.class_path, "bin", b64url_encode(lv.raw.data(), lv.raw.size())};
        it.goodId = lv.id;
    }

    struct Item
    {
        std::string cls;
        Entry good; // the player's own blob as last seen
        BlobId goodId;
        BlobId seen; // the blob at the previous judged sample
        int retries = 0;
        bool done = false;
        double settleUntil = 0;
        double unknownSince = -1;
    };

    std::vector<Item> items_;
    double beganAt_ = 0;
    double lastSampleAt_ = 0;
};
} // namespace x0::modsub

namespace s2x_modsub = x0::modsub;
