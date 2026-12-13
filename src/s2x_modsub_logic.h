#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i)
    {
        h ^= data[i];
        h *= 1099511628211ull;
    }
    return h;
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
} // namespace x0::modsub

namespace s2x_modsub = x0::modsub;
