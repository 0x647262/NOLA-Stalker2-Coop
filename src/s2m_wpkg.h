#pragma once
#include <expected>
#include <cstdint>
#include <string>
#include <vector>

namespace s2m_wpkg
{
struct Pkg
{
    std::string id, guid, cid, ap, data, own;
    std::string camp;
    std::string newestGuid;
    std::string sha256;
    long long size = -1;
    uint64_t hash = 0;
    int kh = -1;
    int hs = -1;
    bool hasHostPos = false;
    float hostPos[3] = {0.0f, 0.0f, 0.0f};
    bool hit = false;
};

struct Frozen
{
    std::string guid, cid;
    std::string newestGuid;
    std::string sha256;
    int kh = -1;
    int hs = -1;
    long long size = -1;
    uint64_t hash = 0;
    long long campSize = 0;
    uint64_t campHash = 0;
};

struct Cached
{
    std::string guid, cid;
    std::string newestGuid;
    std::string sha256;
    int kh = -1;
    int hs = -1;
    long long size = -1;
    uint64_t hash = 0;
    long long campSize = 0;
    uint64_t campHash = 0;
};

struct Stored
{
    std::string id, cid, guid, file;
    int kh = -1;
    int hs = -1;
    long long size = -1;
};

auto fnv64(const char *d, size_t n) -> uint64_t;
auto pkg_hash(const char *d, size_t n) -> uint64_t;
auto pkg_hash(const std::string &d) -> uint64_t;
auto sha256_hex(const char *d, size_t n) -> std::string;
auto sha256_hex(const std::string &d) -> std::string;
auto hex16(uint64_t v) -> std::string;
auto field(const std::string &hdr, const char *k) -> std::string;
auto build_ap(const std::string &log, int kh, const std::string &cid, int &have) -> std::string;
auto pack(const Pkg &k) -> std::string;
auto parse(const std::string &b, Pkg &k, std::string &err) -> bool;

enum class ParseErrCode : uint8_t
{
    MissingHeader,
    BadHeaderFields,
    MissingCampaignHash,
    SizeMismatch,
    ChecksumMismatch,
    BadAppliedRecord,
};
struct ParseErr
{
    ParseErrCode code = ParseErrCode::MissingHeader;
    std::string detail;
};
// Canonical parser: returns the package or a typed error. `parse` below is the bool/string wrapper.
auto parse_expected(const std::string &b) -> std::expected<Pkg, ParseErr>;

auto world_id(long long wallMs) -> std::string;
auto is_world_id(const std::string &id) -> bool;

auto read_file(const std::wstring &p, std::string &out) -> bool;
auto write_atomic(const std::wstring &p, const std::string &data) -> bool;

auto freeze(const std::wstring &br, const std::wstring &savFile, const std::string &guid, int hs, int kh,
            const std::string &cid, std::string &err) -> bool;
auto frozen(const std::wstring &br, Frozen &f, std::string *data, std::string &err, std::string *camp = nullptr)
    -> bool;
auto pack_world(const std::wstring &br, const std::string &req, const std::string &questLog, const std::string &own,
                std::string &out, Frozen &f, std::string &err, const float *hostPos = nullptr) -> bool;
auto pack_world_or_hit(const std::wstring &br, const std::string &req, const std::string &questLog,
                       const std::string &own, uint64_t clientHash, long long clientSize,
                       const std::string &clientSha256, std::string &out, Frozen &f, bool &wasHit, std::string &err,
                       const float *hostPos = nullptr) -> bool;
auto cache_save(const std::wstring &br, const Pkg &k, std::string &err) -> bool;
auto cache_info(const std::wstring &br, Cached &c, std::string &err) -> bool;
auto cache_load(const std::wstring &br, Cached &c, std::string *data, std::string &err, std::string *camp = nullptr)
    -> bool;
auto cache_matches(const std::wstring &br, uint64_t hash, long long size, const std::string &sha256 = {}) -> bool;
auto fulfill_cached(const std::wstring &br, Pkg &k, std::string &err) -> bool;
auto store(const std::wstring &br, const std::string &blob, int keep, Stored &s, std::string &err) -> bool;
auto last(const std::wstring &br, Stored &s) -> bool;
} // namespace s2m_wpkg
