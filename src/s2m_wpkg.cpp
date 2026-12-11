#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "s2m_wpkg.h"
#include "s2m_savefile.h"
#include "nola_utf.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <unordered_map>

namespace s2m_wpkg
{
namespace
{
constexpr size_t kMaxCampBytes = 4u * 1024u * 1024u;
auto narrow(const std::wstring &w) -> std::string
{
    return nola::utf::w2u(w);
}
auto widen(const std::string &s) -> std::wstring
{
    return nola::utf::u2w(s);
}
auto slash(const std::wstring &d) -> std::wstring
{
    if (d.empty() || d.back() == L'\\' || d.back() == L'/')
        return d;
    return d + L"\\";
}
auto tok(const std::string &s) -> bool
{
    if (s.empty() || s.size() > 64)
        return false;
    for (char c : s)
        if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.'))
            return false;
    return true;
}
auto first_line(const std::string &d) -> std::string
{
    size_t e = d.find('\n');
    std::string s = e == std::string::npos ? d : d.substr(0, e);
    while (!s.empty() && (s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    return s;
}
auto data_dir_of_sav(const std::wstring &savFile) -> std::wstring
{
    size_t p = savFile.find_last_of(L"\\/");
    if (p == std::wstring::npos)
        return {};
    return savFile.substr(0, p + 1);
}
auto store_dir_of_data(const std::wstring &dd) -> std::wstring
{
    std::wstring d0 = dd;
    while (!d0.empty() && (d0.back() == L'\\' || d0.back() == L'/'))
        d0.pop_back();
    if (d0.size() < 5)
        return {};
    wchar_t sep = d0[d0.size() - 5];
    if (sep != L'\\' && sep != L'/')
        return {};
    std::wstring tail = d0.substr(d0.size() - 4);
    for (auto &c : tail)
        c = (wchar_t)std::towlower(c);
    if (tail != L"data")
        return {};
    return d0.substr(0, d0.size() - 4);
}
auto is_guid_sav_name(const std::wstring &nm) -> bool
{
    if (nm.size() != 36)
        return false;
    if (nm[32] != L'.' || std::towlower(nm[33]) != L's' || std::towlower(nm[34]) != L'a' ||
        std::towlower(nm[35]) != L'v')
        return false;
    for (size_t i = 0; i < 32; ++i)
    {
        wchar_t c = nm[i];
        bool hex = (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F') || (c >= L'a' && c <= L'f');
        if (!hex)
            return false;
    }
    return true;
}
auto newest_guid_in(const std::wstring &ddir) -> std::string
{
    if (ddir.empty())
        return {};
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((ddir + L"*.sav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    std::wstring best;
    ULONGLONG bm = 0;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm = fd.cFileName;
        if (!is_guid_sav_name(nm))
            continue;
        ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (best.empty() || mt > bm)
        {
            best = nm.substr(0, 32);
            bm = mt;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return narrow(best);
}
auto is_hex64(const std::string &s) -> bool
{
    if (s.size() != 64)
        return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    return true;
}
auto lower_ascii(std::string s) -> std::string
{
    for (char &c : s)
        if (c >= 'A' && c <= 'F')
            c = (char)(c - 'A' + 'a');
    return s;
}
auto rotr32(uint32_t x, uint32_t n) -> uint32_t
{
    return (x >> n) | (x << (32 - n));
}
void sha256_block(uint32_t st[8], const uint8_t blk[64])
{
    static constexpr uint32_t K[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
    {
        const size_t j = (size_t)i * 4;
        w[i] = ((uint32_t)blk[j] << 24) | ((uint32_t)blk[j + 1] << 16) | ((uint32_t)blk[j + 2] << 8) |
               (uint32_t)blk[j + 3];
    }
    for (int i = 16; i < 64; ++i)
    {
        const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; ++i)
    {
        const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t t1 = h + s1 + ch + K[i] + w[i];
        const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
    st[4] += e;
    st[5] += f;
    st[6] += g;
    st[7] += h;
}
} // namespace

auto fnv64(const char *d, size_t n) -> uint64_t
{
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; ++i)
    {
        h ^= (uint8_t)d[i];
        h *= 1099511628211ULL;
    }
    return h;
}
auto pkg_hash(const char *d, size_t n) -> uint64_t
{
    return d ? fnv64(d, n) : fnv64("", 0);
}
auto pkg_hash(const std::string &d) -> uint64_t
{
    return fnv64(d.data(), d.size());
}
auto sha256_hex(const char *d, size_t n) -> std::string
{
    uint32_t st[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    const uint8_t *p = reinterpret_cast<const uint8_t *>(d ? d : "");
    size_t pos = 0;
    while (pos + 64 <= n)
    {
        sha256_block(st, p + pos);
        pos += 64;
    }
    uint8_t tail[128] = {};
    const size_t rem = n - pos;
    if (rem > 0)
        std::memcpy(tail, p + pos, rem);
    tail[rem] = 0x80;
    const size_t total = rem < 56 ? 64 : 128;
    const uint64_t bits = static_cast<uint64_t>(n) * 8ULL;
    for (int i = 0; i < 8; ++i)
        tail[total - 1 - i] = static_cast<uint8_t>((bits >> (8 * i)) & 0xffu);
    sha256_block(st, tail);
    if (total == 128)
        sha256_block(st, tail + 64);
    char out[65];
    for (int i = 0; i < 8; ++i)
        std::snprintf(out + i * 8, 9, "%08x", st[i]);
    return std::string(out, 64);
}
auto sha256_hex(const std::string &d) -> std::string
{
    return sha256_hex(d.data(), d.size());
}
auto hex16(uint64_t v) -> std::string
{
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}
auto field(const std::string &hdr, const char *k) -> std::string
{
    std::string key = std::string(" ") + k + "=";
    size_t p = hdr.find(key);
    if (p == std::string::npos)
        return {};
    p += key.size();
    size_t e = hdr.find(' ', p);
    return hdr.substr(p, e == std::string::npos ? std::string::npos : e - p);
}
auto build_ap(const std::string &log, int kh, const std::string &cid, int &have) -> std::string
{
    std::vector<std::string> order;
    std::unordered_map<std::string, int> cnt;
    have = 0;
    size_t p = 0;
    while (p < log.size() && have < kh)
    {
        size_t e = log.find('\n', p);
        std::string ln = log.substr(p, e == std::string::npos ? std::string::npos : e - p);
        p = e == std::string::npos ? log.size() : e + 1;
        while (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        size_t i = 0;
        while (i < ln.size() && (std::isdigit((unsigned char)ln[i]) || ln[i] == '.'))
            ++i;
        if (i == 0 || i >= ln.size() || ln[i] != '\t' || i + 1 >= ln.size())
            continue;
        std::string ev = ln.substr(i + 1);
        if (!cnt.count(ev))
            order.push_back(ev);
        ++cnt[ev];
        ++have;
    }
    std::string o = "#S2CA 1" + (cid.empty() ? std::string() : " " + cid) + "\n";
    if (!cid.empty())
        o += "W\t" + cid + "\n";
    for (auto &ev : order)
        o += std::to_string(cnt[ev]) + "\t" + ev + "\n";
    return o;
}
static bool parse_i64(const std::string &s, long long &out)
{
    if (s.empty())
        return false;
    char *end = nullptr;
    errno = 0;
    long long v = std::strtoll(s.c_str(), &end, 10);
    if (errno != 0 || end != s.c_str() + s.size())
        return false;
    out = v;
    return true;
}
static bool parse_u64_hex(const std::string &s, uint64_t &out)
{
    if (s.empty())
        return false;
    char *end = nullptr;
    errno = 0;
    unsigned long long v = std::strtoull(s.c_str(), &end, 16);
    if (errno != 0 || end != s.c_str() + s.size())
        return false;
    out = (uint64_t)v;
    return true;
}
static bool parse_f32(const std::string &s, float &out)
{
    if (s.empty())
        return false;
    char *end = nullptr;
    errno = 0;
    float v = std::strtof(s.c_str(), &end);
    if (errno != 0 || end != s.c_str() + s.size() || !std::isfinite(v))
        return false;
    out = v;
    return true;
}
static bool parse_hpos(const std::string &s, float out[3])
{
    size_t c1 = s.find(',');
    if (c1 == std::string::npos)
        return false;
    size_t c2 = s.find(',', c1 + 1);
    if (c2 == std::string::npos || s.find(',', c2 + 1) != std::string::npos)
        return false;
    float v[3] = {};
    if (!parse_f32(s.substr(0, c1), v[0]) || !parse_f32(s.substr(c1 + 1, c2 - c1 - 1), v[1]) ||
        !parse_f32(s.substr(c2 + 1), v[2]))
        return false;
    out[0] = v[0];
    out[1] = v[1];
    out[2] = v[2];
    return true;
}
auto pack(const Pkg &k) -> std::string
{
    const long long sz = k.hit ? k.size : (long long)k.data.size();
    const uint64_t hsh = k.hit ? k.hash : fnv64(k.data.data(), k.data.size());
    std::string s = "S2SX1 id=" + k.id + " guid=" + k.guid + " size=" + std::to_string(sz) + " hash=" + hex16(hsh) +
                    " kh=" + std::to_string(k.kh) + " cid=" + (k.cid.empty() ? std::string("-") : k.cid) +
                    " ap=" + std::to_string(k.ap.size());
    if (k.hit)
        s += " hit=1";
    if (is_hex64(k.sha256))
        s += " sha256=" + lower_ascii(k.sha256);
    if (k.hs >= 0)
        s += " hs=" + std::to_string(k.hs) + " own=" + (k.own.empty() ? std::string("-") : k.own);
    if (k.hasHostPos && std::isfinite(k.hostPos[0]) && std::isfinite(k.hostPos[1]) && std::isfinite(k.hostPos[2]))
    {
        char pb[96];
        std::snprintf(pb, sizeof pb, " hpos=%.1f,%.1f,%.1f", k.hostPos[0], k.hostPos[1], k.hostPos[2]);
        s += pb;
    }
    if (!k.newestGuid.empty())
        s += " newest=" + k.newestGuid;
    if (!k.camp.empty())
        s += " camp=" + std::to_string((long long)k.camp.size()) +
             " camphash=" + hex16(fnv64(k.camp.data(), k.camp.size()));
    return s + "\n" + k.ap + (k.hit ? std::string() : k.data) + k.camp;
}
auto parse_expected(const std::string &b) -> std::expected<Pkg, ParseErr>
{
    Pkg k;
    size_t e = b.find('\n');
    if (b.compare(0, 6, "S2SX1 ") != 0 || e == std::string::npos || e > 2048)
        return std::unexpected(ParseErr{ParseErrCode::MissingHeader, "bad header"});
    std::string hdr = b.substr(0, e);
    k.id = field(hdr, "id");
    k.guid = field(hdr, "guid");
    k.cid = field(hdr, "cid");
    long long sz = 0, khv = -1, apn = 0, hsv = -1, campn = 0;
    uint64_t hsh = 0, campHsh = 0;
    bool okSz = parse_i64(field(hdr, "size"), sz);
    bool okKh = parse_i64(field(hdr, "kh"), khv);
    bool okHash = parse_u64_hex(field(hdr, "hash"), hsh);
    bool okAp = parse_i64(field(hdr, "ap"), apn);
    std::string hitS = field(hdr, "hit");
    bool okHit = hitS.empty() || hitS == "1";
    k.hit = hitS == "1";
    std::string shaS = field(hdr, "sha256");
    if (is_hex64(shaS))
        k.sha256 = lower_ascii(shaS);
    std::string hs = field(hdr, "hs");
    bool okHs = hs.empty() || parse_i64(hs, hsv);
    std::string campS = field(hdr, "camp");
    bool okCamp = campS.empty() || (parse_i64(campS, campn) && campn >= 0 && campn <= (long long)kMaxCampBytes);
    std::string campHashS = field(hdr, "camphash");
    bool hasCampHash = !campHashS.empty();
    bool okCampHash = !hasCampHash || parse_u64_hex(campHashS, campHsh);
    k.size = sz;
    k.kh = (int)khv;
    k.hash = hsh;
    k.hs = hs.empty() ? -1 : (int)hsv;
    k.own = field(hdr, "own");
    if (k.own == "-")
        k.own.clear();
    if (k.cid == "-")
        k.cid.clear();
    std::string ng = field(hdr, "newest");
    if (ng.size() == 32 && tok(ng))
        k.newestGuid = ng;
    std::string hpos = field(hdr, "hpos");
    if (!hpos.empty() && parse_hpos(hpos, k.hostPos))
        k.hasHostPos = true;
    if (!okSz || !okKh || !okHash || !okAp || !okHit || !okHs || !okCamp || !okCampHash || k.id.empty() ||
        k.size <= 0 || apn <= 0 || k.kh < 0)
        return std::unexpected(ParseErr{ParseErrCode::BadHeaderFields, "header fields"});
    if (campn > 0 && !hasCampHash)
        return std::unexpected(ParseErr{ParseErrCode::MissingCampaignHash, "missing campaign hash"});
    const size_t rem = b.size() - e - 1;
    const uint64_t dataBytes = k.hit ? 0ULL : (uint64_t)k.size;
    if ((uint64_t)apn > rem || dataBytes > rem - (uint64_t)apn || (uint64_t)campn != rem - (uint64_t)apn - dataBytes)
        return std::unexpected(
            ParseErr{ParseErrCode::SizeMismatch, "size " + std::to_string(b.size()) + " does not match"});
    k.ap = b.substr(e + 1, (size_t)apn);
    if (!k.hit)
    {
        k.data = b.substr(e + 1 + (size_t)apn, (size_t)k.size);
        if (fnv64(k.data.data(), k.data.size()) != k.hash)
            return std::unexpected(ParseErr{ParseErrCode::ChecksumMismatch, "save hash does not match"});
        if (!k.sha256.empty() && sha256_hex(k.data) != k.sha256)
            return std::unexpected(ParseErr{ParseErrCode::ChecksumMismatch, "save sha256 does not match"});
    }
    if (campn > 0)
    {
        k.camp = b.substr(e + 1 + (size_t)apn + (size_t)dataBytes, (size_t)campn);
        if (fnv64(k.camp.data(), k.camp.size()) != campHsh)
            return std::unexpected(ParseErr{ParseErrCode::ChecksumMismatch, "campaign hash does not match"});
    }
    if (k.ap.compare(0, 7, "#S2CA 1") != 0)
        return std::unexpected(ParseErr{ParseErrCode::BadAppliedRecord, "bad applied record"});
    return k;
}
auto parse(const std::string &b, Pkg &k, std::string &err) -> bool
{
    auto r = parse_expected(b);
    if (!r)
    {
        err = r.error().detail;
        return false;
    }
    k = std::move(*r);
    return true;
}

auto world_id(long long wallMs) -> std::string
{
    std::string d = std::to_string(wallMs < 0 ? 0 : wallMs);
    if (d.size() < 13)
        d = std::string(13 - d.size(), '0') + d;
    return "9" + d;
}
auto is_world_id(const std::string &id) -> bool
{
    if (id.size() != 14 || id[0] != '9')
        return false;
    for (char c : id)
        if (c < '0' || c > '9')
            return false;
    return true;
}

auto read_file(const std::wstring &p, std::string &out) -> bool
{
    out.clear();
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart > (1LL << 30))
    {
        CloseHandle(h);
        return false;
    }
    size_t n = (size_t)sz.QuadPart;
    out.resize(n);
    size_t got = 0;
    while (got < n)
    {
        DWORD r = 0;
        DWORD want = (DWORD)std::min<size_t>(n - got, 1 << 24);
        if (!ReadFile(h, out.data() + got, want, &r, nullptr) || r == 0)
            break;
        got += r;
    }
    CloseHandle(h);
    out.resize(got);
    return got == n;
}
auto write_atomic(const std::wstring &p, const std::string &data) -> bool
{
    std::wstring t = p + L".wptmp";
    HANDLE h = CreateFileW(t.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    size_t put = 0;
    bool ok = true;
    while (put < data.size())
    {
        DWORD w = 0;
        DWORD want = (DWORD)std::min<size_t>(data.size() - put, 1 << 24);
        if (!WriteFile(h, data.data() + put, want, &w, nullptr) || w == 0)
        {
            ok = false;
            break;
        }
        put += w;
    }
    if (ok)
        FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(t.c_str());
        return false;
    }
    std::string back;
    return read_file(p, back) && back.size() == data.size() &&
           fnv64(back.data(), back.size()) == fnv64(data.data(), data.size());
}

auto freeze(const std::wstring &br0, const std::wstring &savFile, const std::string &guid, int hs, int kh,
            const std::string &cid, std::string &err) -> bool
{
    std::wstring br = slash(br0);
    if (br.empty())
    {
        err = "no bridge folder";
        return false;
    }
    if (guid.size() != 32 || !tok(guid))
    {
        err = "bad guid";
        return false;
    }
    if (kh < 0 || hs < 0)
    {
        err = "no kh/hs";
        return false;
    }
    std::string d;
    if (!read_file(savFile, d) || d.size() < 1024)
    {
        err = "save " + guid.substr(0, 8) + " unreadable";
        return false;
    }
    uint32_t rs = 0;
    std::string st, e;
    if (!s2m_savefile::file_split(d, rs, st, e))
    {
        err = "save " + guid.substr(0, 8) + ": " + e;
        return false;
    }
    uint64_t h = fnv64(d.data(), d.size());
    std::string sha = sha256_hex(d);
    if (!write_atomic(br + L"wp_host.sav", d))
    {
        err = "wp_host.sav not written";
        return false;
    }
    std::wstring dd = data_dir_of_sav(savFile);
    std::wstring storeDir = store_dir_of_data(dd);
    std::string newest;
    long long campSize = 0;
    uint64_t campHash = 0;
    if (!storeDir.empty())
    {
        newest = newest_guid_in(dd);
        std::string camp;
        if (read_file(storeDir + L"CampaignsSave.sav", camp) && !camp.empty() && camp.size() <= kMaxCampBytes)
        {
            if (write_atomic(br + L"wp_host_camp.sav", camp))
            {
                campSize = (long long)camp.size();
                campHash = fnv64(camp.data(), camp.size());
            }
        }
    }
    if (campSize == 0)
        DeleteFileW((br + L"wp_host_camp.sav").c_str());
    std::string hd = "#S2WP 1 guid=" + guid + " kh=" + std::to_string(kh) + " hs=" + std::to_string(hs) +
                     " cid=" + (cid.empty() ? std::string("-") : cid) + " size=" + std::to_string((long long)d.size()) +
                     " hash=" + hex16(h) + " sha256=" + sha;
    if (newest.size() == 32 && tok(newest))
        hd += " newest=" + newest;
    if (campSize > 0)
        hd += " camp_size=" + std::to_string(campSize) + " camp_hash=" + hex16(campHash);
    hd += "\n";
    if (!write_atomic(br + L"wp_host.txt", hd))
    {
        err = "wp_host.txt not written";
        return false;
    }
    return true;
}
template <typename Meta>
static bool parse_wp_meta(const std::string &hd, std::string_view magic, Meta &m, std::string &err, const char *badMsg,
                          const char *fieldsMsg)
{
    if (hd.compare(0, magic.size(), magic.data(), magic.size()) != 0)
    {
        err = badMsg;
        return false;
    }
    m.guid = field(hd, "guid");
    m.cid = field(hd, "cid");
    if (m.cid == "-")
        m.cid.clear();
    m.kh = atoi(field(hd, "kh").c_str());
    m.hs = atoi(field(hd, "hs").c_str());
    m.size = _atoi64(field(hd, "size").c_str());
    m.hash = _strtoui64(field(hd, "hash").c_str(), nullptr, 16);
    m.newestGuid.clear();
    m.sha256.clear();
    m.campSize = 0;
    m.campHash = 0;
    std::string sha = field(hd, "sha256");
    if (is_hex64(sha))
        m.sha256 = lower_ascii(sha);
    std::string ng = field(hd, "newest");
    if (ng.size() == 32 && tok(ng))
        m.newestGuid = ng;
    long long csz = 0;
    uint64_t chsh = 0;
    if (parse_i64(field(hd, "camp_size"), csz) && csz > 0 && csz <= (long long)kMaxCampBytes &&
        parse_u64_hex(field(hd, "camp_hash"), chsh))
    {
        m.campSize = csz;
        m.campHash = chsh;
    }
    if (m.guid.size() != 32 || m.size <= 0 || m.kh < 0 || m.hs < 0)
    {
        err = fieldsMsg;
        return false;
    }
    return true;
}
auto frozen(const std::wstring &br0, Frozen &f, std::string *data, std::string &err, std::string *camp) -> bool
{
    std::wstring br = slash(br0);
    std::string t;
    if (!read_file(br + L"wp_host.txt", t))
    {
        err = "no frozen host save";
        return false;
    }
    std::string hd = first_line(t);
    if (!parse_wp_meta(hd, "#S2WP 1 ", f, err, "bad wp_host.txt", "wp_host.txt fields"))
        return false;
    if (camp)
        camp->clear();
    if (!data)
        return true;
    if (!read_file(br + L"wp_host.sav", *data) || (long long)data->size() != f.size ||
        fnv64(data->data(), data->size()) != f.hash || (!f.sha256.empty() && sha256_hex(*data) != f.sha256))
    {
        err = "wp_host.sav does not match wp_host.txt";
        return false;
    }
    if (camp && f.campSize > 0)
    {
        std::string c;
        if (read_file(br + L"wp_host_camp.sav", c) && (long long)c.size() == f.campSize &&
            fnv64(c.data(), c.size()) == f.campHash)
            *camp = std::move(c);
    }
    return true;
}
auto pack_world(const std::wstring &br, const std::string &req, const std::string &questLog, const std::string &own,
                std::string &out, Frozen &f, std::string &err, const float *hostPos) -> bool
{
    bool wasHit = false;
    return pack_world_or_hit(br, req, questLog, own, 0, -1, std::string(), out, f, wasHit, err, hostPos);
}
auto pack_world_or_hit(const std::wstring &br0, const std::string &req, const std::string &questLog,
                       const std::string &own, uint64_t clientHash, long long clientSize,
                       const std::string &clientSha256, std::string &out, Frozen &f, bool &wasHit, std::string &err,
                       const float *hostPos) -> bool
{
    wasHit = false;
    if (!is_world_id(req))
    {
        err = "not a world request";
        return false;
    }
    std::wstring br = slash(br0);
    if (!frozen(br, f, nullptr, err))
        return false;
    const bool shaMatch = clientSha256.empty() || (!f.sha256.empty() && lower_ascii(clientSha256) == f.sha256);
    const bool hashMatch = clientSize > 0 && clientSize == f.size && clientHash == f.hash && shaMatch;
    Pkg k;
    if (hashMatch)
    {
        k.hit = true;
        k.size = f.size;
        k.hash = f.hash;
        k.sha256 = f.sha256;
        if (f.campSize > 0)
        {
            std::string c;
            if (read_file(br + L"wp_host_camp.sav", c) && (long long)c.size() == f.campSize &&
                fnv64(c.data(), c.size()) == f.campHash)
                k.camp = std::move(c);
        }
        wasHit = true;
    }
    else
    {
        if (!frozen(br, f, &k.data, err, &k.camp))
            return false;
        k.sha256 = f.sha256;
    }
    int have = 0;
    k.ap = build_ap(questLog, f.kh, f.cid, have);
    if (have < f.kh)
    {
        err = "quest_log.txt has " + std::to_string(have) + " events, kh=" + std::to_string(f.kh);
        return false;
    }
    k.id = req;
    k.guid = f.guid;
    k.cid = f.cid;
    k.kh = f.kh;
    k.hs = f.hs;
    k.own = own;
    k.newestGuid = f.newestGuid;
    if (hostPos && std::isfinite(hostPos[0]) && std::isfinite(hostPos[1]) && std::isfinite(hostPos[2]))
    {
        k.hasHostPos = true;
        k.hostPos[0] = hostPos[0];
        k.hostPos[1] = hostPos[1];
        k.hostPos[2] = hostPos[2];
    }
    out = pack(k);
    return true;
}
auto cache_save(const std::wstring &br0, const Pkg &k, std::string &err) -> bool
{
    std::wstring br = slash(br0);
    if (br.empty())
    {
        err = "no bridge folder";
        return false;
    }
    if (k.hit || k.data.empty() || k.guid.size() != 32 || !tok(k.guid) || k.kh < 0 || k.hs < 0)
    {
        err = "invalid world package for cache";
        return false;
    }
    uint64_t h = fnv64(k.data.data(), k.data.size());
    std::string sha = is_hex64(k.sha256) ? lower_ascii(k.sha256) : sha256_hex(k.data);
    if (!write_atomic(br + L"wp_cache.sav", k.data))
    {
        err = "wp_cache.sav not written";
        return false;
    }
    long long campSize = 0;
    uint64_t campHash = 0;
    if (!k.camp.empty() && k.camp.size() <= kMaxCampBytes)
    {
        if (write_atomic(br + L"wp_cache_camp.sav", k.camp))
        {
            campSize = (long long)k.camp.size();
            campHash = fnv64(k.camp.data(), k.camp.size());
        }
    }
    if (campSize == 0)
        DeleteFileW((br + L"wp_cache_camp.sav").c_str());
    std::string hd = "#S2WPC 1 guid=" + k.guid + " kh=" + std::to_string(k.kh) + " hs=" + std::to_string(k.hs) +
                     " cid=" + (k.cid.empty() ? std::string("-") : k.cid) +
                     " size=" + std::to_string((long long)k.data.size()) + " hash=" + hex16(h) + " sha256=" + sha;
    if (k.newestGuid.size() == 32 && tok(k.newestGuid))
        hd += " newest=" + k.newestGuid;
    if (campSize > 0)
        hd += " camp_size=" + std::to_string(campSize) + " camp_hash=" + hex16(campHash);
    hd += "\n";
    if (!write_atomic(br + L"wp_cache.txt", hd))
    {
        err = "wp_cache.txt not written";
        return false;
    }
    return true;
}
auto cache_info(const std::wstring &br0, Cached &c, std::string &err) -> bool
{
    std::wstring br = slash(br0);
    std::string t;
    if (!read_file(br + L"wp_cache.txt", t))
    {
        err = "no cached world save";
        return false;
    }
    return parse_wp_meta(first_line(t), "#S2WPC 1 ", c, err, "bad wp_cache.txt", "wp_cache.txt fields");
}
auto cache_load(const std::wstring &br0, Cached &c, std::string *data, std::string &err, std::string *camp) -> bool
{
    std::wstring br = slash(br0);
    if (!cache_info(br, c, err))
        return false;
    if (camp)
        camp->clear();
    if (!data)
        return true;
    if (!read_file(br + L"wp_cache.sav", *data) || (long long)data->size() != c.size ||
        fnv64(data->data(), data->size()) != c.hash || (!c.sha256.empty() && sha256_hex(*data) != c.sha256))
    {
        data->clear();
        err = "wp_cache.sav does not match wp_cache.txt";
        return false;
    }
    if (camp && c.campSize > 0)
    {
        std::string cc;
        if (read_file(br + L"wp_cache_camp.sav", cc) && (long long)cc.size() == c.campSize &&
            fnv64(cc.data(), cc.size()) == c.campHash)
            *camp = std::move(cc);
    }
    return true;
}
auto cache_matches(const std::wstring &br0, uint64_t hash, long long size, const std::string &sha256) -> bool
{
    if (size <= 0)
        return false;
    Cached c;
    std::string err;
    if (!cache_info(br0, c, err))
        return false;
    if (c.size != size || c.hash != hash)
        return false;
    if (!sha256.empty() && (c.sha256.empty() || lower_ascii(sha256) != c.sha256))
        return false;
    return true;
}
auto fulfill_cached(const std::wstring &br0, Pkg &k, std::string &err) -> bool
{
    if (!k.hit)
        return true;
    Cached c;
    std::string data, camp;
    if (!cache_load(br0, c, &data, err, k.camp.empty() ? &camp : nullptr))
        return false;
    if ((long long)data.size() != k.size || fnv64(data.data(), data.size()) != k.hash)
    {
        err = "cached save hash/size mismatch";
        return false;
    }
    if (!k.sha256.empty() && sha256_hex(data) != lower_ascii(k.sha256))
    {
        err = "cached save sha256 mismatch";
        return false;
    }
    k.data = std::move(data);
    if (k.camp.empty() && !camp.empty())
        k.camp = std::move(camp);
    k.hit = false;
    return true;
}

auto store(const std::wstring &br0, const std::string &blob, int keep, Stored &s, std::string &err) -> bool
{
    std::wstring br = slash(br0);
    Pkg k;
    if (!parse(blob, k, err))
        return false;
    if (k.hit && !fulfill_cached(br, k, err))
        return false;
    if (!is_world_id(k.id))
    {
        err = "package " + k.id + " is not a world package";
        return false;
    }
    if (k.hs < 0)
    {
        err = "world package without hs";
        return false;
    }
    if (!k.cid.empty() && !tok(k.cid))
    {
        err = "bad campaign id";
        return false;
    }
    uint32_t rs = 0;
    std::string st, e;
    if (!s2m_savefile::file_split(k.data, rs, st, e))
    {
        err = "world save: " + e;
        return false;
    }
    std::wstring dir = br + L"wp_in\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::string cid = k.cid.empty() ? std::string("nocid") : k.cid;
    std::string name = cid + "__" + k.id + ".pkg";
    const std::string &toWrite = blob.find(" hit=1") != std::string::npos ? pack(k) : blob;
    if (!write_atomic(dir + widen(name), toWrite))
    {
        err = name + " not written";
        return false;
    }
    s.id = k.id;
    s.cid = k.cid;
    s.guid = k.guid;
    s.kh = k.kh;
    s.hs = k.hs;
    s.size = (long long)k.data.size();
    s.file = name;
    char ln[600];
    std::snprintf(ln, sizeof ln, "#S2WPIN 1 id=%s cid=%s kh=%d hs=%d guid=%s size=%lld file=%s own=%s\n", s.id.c_str(),
                  cid.c_str(), s.kh, s.hs, s.guid.c_str(), s.size, name.c_str(), k.own.empty() ? "-" : k.own.c_str());
    if (!write_atomic(dir + L"last.txt", ln))
    {
        err = "last.txt not written";
        return false;
    }
    std::vector<std::string> mine;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + widen(cid) + L"__*.pkg").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                mine.push_back(narrow(fd.cFileName));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(mine.begin(), mine.end());
    int drop = (int)mine.size() - std::max(1, keep);
    for (int i = 0; i < drop; ++i)
        if (mine[(size_t)i] != name)
            DeleteFileW((dir + widen(mine[(size_t)i])).c_str());
    return true;
}
auto last(const std::wstring &br0, Stored &s) -> bool
{
    std::wstring br = slash(br0);
    std::string t;
    if (!read_file(br + L"wp_in\\last.txt", t))
        return false;
    std::string hd = first_line(t);
    if (hd.compare(0, 10, "#S2WPIN 1 ") != 0)
        return false;
    s.id = field(hd, "id");
    s.cid = field(hd, "cid");
    if (s.cid == "nocid")
        s.cid.clear();
    s.kh = atoi(field(hd, "kh").c_str());
    s.hs = atoi(field(hd, "hs").c_str());
    s.guid = field(hd, "guid");
    s.size = _atoi64(field(hd, "size").c_str());
    s.file = field(hd, "file");
    return is_world_id(s.id) && !s.file.empty();
}
} // namespace s2m_wpkg
