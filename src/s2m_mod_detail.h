#pragma once
#include "nola_hash.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace s2m
{
namespace moddetail
{
inline std::string safe_path(std::string p)
{
    std::string o;
    o.reserve(p.size());
    for (char ch : p)
    {
        unsigned char u = (unsigned char)ch;
        if (ch == '\\')
        {
            o += '/';
            continue;
        }
        bool safe = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || ch == '/' ||
                    ch == '.' || ch == '_' || ch == '-' || ch == ' ' || ch == '+' || ch == '(' || ch == ')' ||
                    ch == '[' || ch == ']' || ch == '@' || ch == ',' || ch == '!' || ch == '$' || ch == '&' ||
                    ch == '\'' || ch == '~';
        if (safe)
        {
            o += ch;
            continue;
        }
        char b[4];
        std::snprintf(b, sizeof b, "%%%02X", (unsigned)u);
        o += b;
    }
    return o;
}

inline std::string unescape_path(const std::string &p)
{
    std::string o;
    o.reserve(p.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < p.size(); ++i)
    {
        if (p[i] == '%' && i + 2 < p.size())
        {
            int a = hex(p[i + 1]), b = hex(p[i + 2]);
            if (a >= 0 && b >= 0)
            {
                o += (char)((a << 4) | b);
                i += 2;
                continue;
            }
        }
        o += p[i];
    }
    return o;
}

struct Variants
{
    std::string full;   // F;... when the whole file list fit the cap, otherwise empty
    std::string group;  // G;... (T; when some groups were omitted)
    std::string shortv; // G;<all>=<count>=<digest>;  always small enough for a header
    bool fullComplete = false;
};

// Build the detail variants once from the manifest lines ("path\tsize\thash").
// Records are never cut: a variant either contains a whole record or stops
// before it, and the truncated group form is marked with T; as before.
inline Variants build(const std::vector<std::string> &lines, size_t cap = 700)
{
    Variants v;
    if (lines.empty())
        return v;
    auto field = [](const std::string &line, std::string &path, std::string &hash) {
        size_t a = line.find('\t');
        size_t b = line.rfind('\t');
        if (a == std::string::npos || b == a)
            return false;
        path = line.substr(0, a);
        hash = line.substr(b + 1);
        return true;
    };
    v.full = "F;";
    v.fullComplete = true;
    for (auto &line : lines)
    {
        std::string path, hash;
        if (!field(line, path, hash))
            continue;
        path = safe_path(path);
        if (v.full.size() + path.size() + hash.size() + 2 > cap)
        {
            v.fullComplete = false;
            break;
        }
        v.full += path;
        v.full += '=';
        v.full += hash;
        v.full += ';';
    }
    if (!v.fullComplete)
        v.full.clear();
    auto group_path = [](const std::string &p) {
        std::string lp = p;
        for (char &ch : lp)
            if (ch >= 'A' && ch <= 'Z')
                ch = (char)(ch - 'A' + 'a');
        static const std::string ue1 = "binaries/win64/ue4ss/mods/";
        static const std::string ue2 = "ue4ss/mods/";
        for (const std::string &ue : {ue1, ue2})
        {
            if (lp.rfind(ue, 0) == 0)
            {
                size_t e = p.find('/', ue.size());
                if (e != std::string::npos)
                    return p.substr(0, e);
            }
        }
        return p;
    };
    struct Group
    {
        int n = 0;
        nola::hash::Xxh64 h;
    };
    std::map<std::string, Group> groups;
    nola::hash::Xxh64 all;
    for (auto &line : lines)
    {
        std::string path, hash;
        if (!field(line, path, hash))
            continue;
        Group &g = groups[group_path(safe_path(path))];
        ++g.n;
        g.h.update(line.data(), line.size());
        g.h.update("\n", 1);
        all.update(line.data(), line.size());
        all.update("\n", 1);
    }
    v.group = "G;";
    size_t omitted = 0;
    for (auto &[path, g] : groups)
    {
        std::string line = path + "=" + std::to_string(g.n) + "=" + nola::hash::hex64(g.h.digest()) + ";";
        if (v.group.size() + line.size() > cap)
        {
            ++omitted;
            continue;
        }
        v.group += line;
    }
    if (omitted)
        v.group[0] = 'T';
    v.shortv = "G;all=" + std::to_string(lines.size()) + "=" + nola::hash::hex64(all.digest()) + ";";
    return v;
}

// Pick the most precise variant that fits a "#MH:" payload budget. budget <= 0
// means no usable measurement yet: send only the short variant; the output path
// also has a per-peer datagram fallback.
inline std::string pick(const Variants &v, int budget)
{
    if (budget <= 0)
        return v.shortv;
    size_t fit = budget > 4 ? (size_t)budget - 4 : 0; // the bridge adds "#MH:"
    if (!v.full.empty() && v.full.size() <= fit)
        return v.full;
    if (!v.group.empty() && v.group.size() <= fit)
        return v.group;
    if (!v.shortv.empty() && v.shortv.size() <= fit)
        return v.shortv;
    return {};
}

// Manifest hygiene. Inputs are lowercase with backslash separators (scan_dir relPrefix and entry names after
// lower_ws()). Pure STL: is_hot_copy_name mirrors x0::hot::logic::is_copy_name in s2x_hot_logic.h, which
// includes Windows.h and therefore cannot be included here.
inline bool ends_with_sv(std::string_view s, std::string_view e)
{
    return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0;
}

inline bool is_hot_copy_name(std::string_view n)
{
    if (n.size() < 11 || n.substr(0, 4) != "hot_" || !ends_with_sv(n, ".dll"))
        return false;
    std::string_view mid = n.substr(4, n.size() - 8);
    size_t u = mid.find('_');
    if (u == std::string_view::npos || u == 0 || u + 1 >= mid.size())
        return false;
    for (size_t k = 0; k < mid.size(); ++k)
        if (k != u && (mid[k] < '0' || mid[k] > '9'))
            return false;
    return true;
}

inline bool skip_manifest_file(std::string_view rel_dir_low, std::string_view file_name_low)
{
    constexpr std::string_view kDlls = "ue4ss\\mods\\nolanative\\dlls";
    constexpr std::string_view kNola = "ue4ss\\mods\\nolanative";
    if (rel_dir_low == kDlls && (file_name_low.find(".prev") != std::string_view::npos ||
                                 ends_with_sv(file_name_low, ".new") || is_hot_copy_name(file_name_low)))
        return true;
    if (rel_dir_low == kNola && file_name_low == "mod_build_manifest.txt")
        return true;
    return file_name_low == "thumbs.db" || file_name_low == ".ds_store" || ends_with_sv(file_name_low, ".log") ||
           ends_with_sv(file_name_low, ".tmp") || ends_with_sv(file_name_low, ".bak") ||
           ends_with_sv(file_name_low, ".disabled");
}

// Skips every pack_data\<sig> subtree except the active pak sig. An empty or "vanilla" active sig skips all.
inline bool skip_manifest_dir(std::string_view rel_dir_low, std::string_view child_dir_low,
                              std::string_view active_pak_sig_low)
{
    constexpr std::string_view kPackData = "ue4ss\\mods\\nolanative\\pack_data";
    if (rel_dir_low != kPackData)
        return false;
    if (active_pak_sig_low.empty() || active_pak_sig_low == "vanilla")
        return true;
    return child_dir_low != active_pak_sig_low;
}

} // namespace moddetail
} // namespace s2m
