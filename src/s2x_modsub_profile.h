#pragma once
// Per-player profile file: the subsystem blobs that belong to the player rather than to a campaign.
// One TLV file per player (`<ckey>.sav`, so a cloud sync of the save folder carries it to the player's other PCs),
// one entry per class, replaced atomically.
#include "nola_fs.h"
#include "nola_tlv.h"
#include "s2x_modsub_logic.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace x0::modsub
{
// The game keeps at most 10 MB per mod in a save. The profile file never grows past that, and no single blob does.
inline constexpr size_t kProfileMaxBytes = 10 * 1024 * 1024;
inline constexpr uint16_t kProfileVersion = 1;

namespace profile_tag
{
inline constexpr uint16_t kVersion = 1; // u16, first record
inline constexpr uint16_t kEntry = 2;   // nested: kClass + kBlob
inline constexpr uint16_t kClass = 1;   // string, class path
inline constexpr uint16_t kBlob = 2;    // raw DataForSave bytes
} // namespace profile_tag

struct ProfileEntry
{
    std::string class_path;
    std::string blob;
};

inline bool profile_ckey_ok(std::string_view s)
{
    if (s.empty() || s.size() > 32)
        return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-'))
            return false;
    return true;
}

// Empty when the entries do not fit: too many, an invalid class, an empty blob, or a frame over kProfileMaxBytes.
inline std::string encode_profile(const std::vector<ProfileEntry> &entries)
{
    if (entries.size() > kMaxEntries)
        return {};
    nola::tlv::Writer body;
    body.write_u16(profile_tag::kVersion, kProfileVersion);
    for (const auto &e : entries)
    {
        if (!class_path_valid(e.class_path) || e.blob.empty() || e.blob.size() > kProfileMaxBytes)
            return {};
        nola::tlv::Writer inner;
        inner.write_str(profile_tag::kClass, e.class_path);
        inner.write_str(profile_tag::kBlob, e.blob);
        body.write_span(profile_tag::kEntry, inner.bytes());
        if (body.bytes().size() + nola::tlv::kFrameHeaderBytes > kProfileMaxBytes)
            return {};
    }
    const std::vector<uint8_t> frame = nola::tlv::pack_frame(body.bytes());
    if (frame.size() > kProfileMaxBytes)
        return {};
    return std::string(reinterpret_cast<const char *>(frame.data()), frame.size());
}

// False on a damaged frame or record. Unknown tags (a newer build's fields) are skipped; a class that appears twice
// keeps its last blob.
inline bool decode_profile(std::string_view bytes, std::vector<ProfileEntry> &out)
{
    out.clear();
    std::span<const uint8_t> body;
    if (!nola::tlv::unpack_frame({reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()}, body))
        return false;
    nola::tlv::Reader rd(body);
    uint16_t tag = 0;
    std::span<const uint8_t> pl;
    while (rd.next(tag, pl))
    {
        if (tag != profile_tag::kEntry)
            continue;
        nola::tlv::Reader in(pl);
        ProfileEntry e;
        uint16_t itag = 0;
        std::span<const uint8_t> ipl;
        while (in.next(itag, ipl))
        {
            if (itag == profile_tag::kClass)
                e.class_path = std::string(nola::tlv::Reader::as_str(ipl));
            else if (itag == profile_tag::kBlob)
                e.blob = std::string(nola::tlv::Reader::as_str(ipl));
        }
        if (in.corrupt())
        {
            out.clear();
            return false;
        }
        if (!class_path_valid(e.class_path) || e.blob.empty())
            continue;
        auto it =
            std::find_if(out.begin(), out.end(), [&](const ProfileEntry &x) { return x.class_path == e.class_path; });
        if (it != out.end())
            it->blob = std::move(e.blob);
        else if (out.size() < kMaxEntries)
            out.push_back(std::move(e));
    }
    if (rd.corrupt())
    {
        out.clear();
        return false;
    }
    return true;
}

enum class ProfilePut : uint8_t
{
    stored,
    unchanged,
    bad_args, // invalid ckey or class, or an empty blob
    too_big,  // the blob or the whole file would pass kProfileMaxBytes (or kMaxEntries entries); file untouched
    io_error,
};

// Profile files of one directory. Each file is re-read when its size or write time changed since the last read
// (a cloud sync may replace it while the game runs). Thread safe.
class ProfileStore
{
  public:
    explicit ProfileStore(std::filesystem::path dir) : dir_(std::move(dir))
    {
    }

    const std::filesystem::path &dir() const
    {
        return dir_;
    }

    std::filesystem::path path_for(std::string_view ckey) const
    {
        return dir_ / (std::string(ckey) + ".sav");
    }

    // `corrupt` is set when the file was read in full, twice with the same bytes, and those bytes are not a profile.
    // A file that could not be read (another process holds it, a cloud sync is writing it) is neither corrupt nor
    // cached: the answer is "nothing" now and the next call reads it again.
    bool get(std::string_view ckey, std::string_view cls, std::string &out, bool *corrupt = nullptr)
    {
        out.clear();
        if (corrupt)
            *corrupt = false;
        if (!profile_ckey_ok(ckey))
            return false;
        std::lock_guard<std::mutex> lk(mu_);
        const File &f = refresh(std::string(ckey));
        if (corrupt)
            *corrupt = f.corrupt;
        for (const auto &e : f.entries)
            if (e.class_path == cls)
            {
                out = e.blob;
                return true;
            }
        return false;
    }

    ProfilePut put(std::string_view ckey, std::string_view cls, std::string_view bytes, bool *corrupt = nullptr)
    {
        if (corrupt)
            *corrupt = false;
        if (!profile_ckey_ok(ckey) || !class_path_valid(cls) || bytes.empty())
            return ProfilePut::bad_args;
        if (bytes.size() > kProfileMaxBytes)
            return ProfilePut::too_big;
        std::lock_guard<std::mutex> lk(mu_);
        const std::string key(ckey);
        File f = refresh(key);
        if (f.transient)
            return ProfilePut::io_error; // never rewrite a file this call could not read
        if (corrupt)
            *corrupt = f.corrupt;
        auto it = std::find_if(f.entries.begin(), f.entries.end(),
                               [&](const ProfileEntry &e) { return e.class_path == cls; });
        if (it != f.entries.end())
        {
            if (it->blob == bytes)
                return ProfilePut::unchanged;
            it->blob.assign(bytes);
        }
        else
            f.entries.push_back({std::string(cls), std::string(bytes)});
        const std::string frame = encode_profile(f.entries);
        if (frame.empty())
            return ProfilePut::too_big;
        const std::filesystem::path p = path_for(ckey);
        std::error_code ec;
        if (f.corrupt)
            keep_bad_copy(p, ckey);
        if (!nola::fs::write_atomic(p, frame))
            return ProfilePut::io_error;
        f.corrupt = false;
        stamp(p, f);
        files_[key] = std::move(f);
        return ProfilePut::stored;
    }

  private:
    static constexpr size_t kBadKeep = 3;

    // Moves an undecodable file aside as `<ckey>.sav.<unix ms>.bad` (the name stays out of a cloud sync of `.sav`
    // files) and drops all but the newest kBadKeep such copies.
    void keep_bad_copy(const std::filesystem::path &p, std::string_view ckey)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        fs::path bad = p;
        bad += "." + std::to_string(ms) + ".bad";
        fs::rename(p, bad, ec);
        const std::string prefix = std::string(ckey) + ".sav.";
        std::vector<std::string> names;
        for (fs::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec))
        {
            const std::string n = it->path().filename().string();
            if (n.size() > prefix.size() + 4 && n.compare(0, prefix.size(), prefix) == 0 &&
                n.compare(n.size() - 4, 4, ".bad") == 0)
                names.push_back(n);
        }
        ec.clear();
        // Same-length millisecond stamps sort in time order.
        std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) {
            return a.size() != b.size() ? a.size() < b.size() : a < b;
        });
        for (size_t i = 0; i + kBadKeep < names.size(); ++i)
            fs::remove(dir_ / names[i], ec);
    }

    static bool read_all(const std::filesystem::path &p, uintmax_t size, std::string &raw)
    {
        raw.clear();
        std::ifstream in(p, std::ios::binary);
        if (!in)
            return false;
        raw.assign(static_cast<size_t>(size), '\0');
        in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
        if (static_cast<size_t>(in.gcount()) != raw.size())
        {
            raw.clear();
            return false;
        }
        return true;
    }

    struct File
    {
        std::vector<ProfileEntry> entries;
        bool transient = false; // present but unreadable right now
        bool corrupt = false;
        bool present = false;
        uintmax_t size = 0;
        int64_t mtime = 0;
        bool loaded = false;
    };

    static void stamp(const std::filesystem::path &p, File &f)
    {
        std::error_code ec;
        f.size = std::filesystem::file_size(p, ec);
        if (ec)
            f.size = 0;
        const auto t = std::filesystem::last_write_time(p, ec);
        f.mtime = ec ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
        f.present = true;
        f.loaded = true;
    }

    static const File &transient(File &cur)
    {
        cur.entries.clear();
        cur.corrupt = false;
        cur.transient = true;
        cur.loaded = false; // read again next time
        return cur;
    }

    const File &refresh(const std::string &key)
    {
        const std::filesystem::path p = path_for(key);
        File &cur = files_[key];
        std::error_code ec;
        if (!std::filesystem::exists(p, ec) || ec)
        {
            cur = File{};
            cur.loaded = true;
            return cur;
        }
        File probe;
        stamp(p, probe);
        if (cur.loaded && cur.present && cur.size == probe.size && cur.mtime == probe.mtime)
            return cur;
        cur = File{};
        cur.size = probe.size;
        cur.mtime = probe.mtime;
        cur.present = true;
        cur.loaded = true;
        if (probe.size > kProfileMaxBytes + 4096)
        {
            cur.corrupt = true; // no profile this build writes is that large
            return cur;
        }
        std::string raw;
        if (!read_all(p, probe.size, raw))
            return transient(cur);
        if (decode_profile(raw, cur.entries))
            return cur;
        // Undecodable: a writer may have been mid-replace. Only the same bytes twice in a row count as damage.
        std::string again;
        if (!read_all(p, probe.size, again) || again != raw)
            return transient(cur);
        cur.entries.clear();
        cur.corrupt = true;
        return cur;
    }

    std::filesystem::path dir_;
    std::mutex mu_;
    std::map<std::string, File> files_;
};
} // namespace x0::modsub
