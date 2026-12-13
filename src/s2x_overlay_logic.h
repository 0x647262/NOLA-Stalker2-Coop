#pragma once
// Pure, header-only runtime TSV overlay engine & ~mods pak_sig calculator.
// Zero Win32/UE dependencies so it is directly unit-testable in tests/x0.

#include "nola_hash.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace x0::overlay
{
struct PakEntry
{
    std::string relpath;
    uint64_t size = 0;
    uint64_t content_xxh64 = 0;
};

inline std::string ascii_lower(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}

inline bool is_pak_ext(std::string_view rel_lower)
{
    return rel_lower.size() >= 4 && rel_lower.compare(rel_lower.size() - 4, 4, ".pak") == 0;
}

inline bool is_nola_self_pak(std::string_view rel_lower)
{
    size_t sl = rel_lower.find_last_of('/');
    std::string_view base = (sl == std::string_view::npos) ? rel_lower : rel_lower.substr(sl + 1);
    return base.size() >= 6 && base.compare(0, 6, "zzzzzz") == 0 && base.find("_nola") != std::string_view::npos;
}

// Stalker2/Content/NOLA/pak_meta.txt contract, written by tools/gen_pak.py.
struct PakMeta
{
    int schema = 0;
    bool s2p_folded = false;
    bool loot_body_proto = false;
    long long node_count = 0;
    long long file_count = 0;
    std::string static_sha16;
};

inline std::string_view trim_view(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

inline bool parse_sv_int(std::string_view v, long long &out)
{
    v = trim_view(v);
    bool neg = false;
    if (!v.empty() && (v.front() == '-' || v.front() == '+'))
    {
        neg = v.front() == '-';
        v.remove_prefix(1);
    }
    if (v.empty())
        return false;
    long long n = 0;
    for (char c : v)
    {
        if (c < '0' || c > '9')
            return false;
        n = n * 10 + (c - '0');
    }
    out = neg ? -n : n;
    return true;
}

// Splits text into trimmed key/value pairs. Blank, comment and separator-less lines are skipped.
template <class F> inline void for_each_kv(std::string_view text, F &&fn)
{
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t e = text.find('\n', pos);
        std::string_view line = text.substr(pos, (e == std::string_view::npos) ? std::string_view::npos : e - pos);
        pos = (e == std::string_view::npos) ? text.size() : e + 1;
        line = trim_view(line);
        if (line.empty() || line.front() == '#')
            continue;
        size_t eq = line.find('=');
        if (eq == std::string_view::npos)
            continue;
        fn(trim_view(line.substr(0, eq)), trim_view(line.substr(eq + 1)));
    }
}

enum class ParseErrCode : uint8_t
{
    Empty,
    InvalidInt,
    MissingRequired
};
struct ParseErr
{
    ParseErrCode code = ParseErrCode::Empty;
    std::string detail;
};

// First-problem recorder shared by the tolerant and strict pak meta parsers.
inline void finish_pak_meta_err(std::optional<ParseErr> &err, bool sawPair, bool sawSchema)
{
    if (!sawPair)
        err = ParseErr{ParseErrCode::Empty, "no key=value pairs"};
    else if (!sawSchema && !err)
        err = ParseErr{ParseErrCode::MissingRequired, "pak_schema"};
}

// Tolerant key=value parser core: unknown keys, comments and malformed values are skipped, so an
// older/newer pak can still report its schema instead of failing the whole boot check. The first
// problem is recorded in err for the strict wrapper.
inline PakMeta parse_nola_pak_meta_core(std::string_view text, std::optional<ParseErr> &err)
{
    PakMeta m;
    bool sawPair = false;
    bool sawSchema = false;
    auto invalid = [&](std::string_view k) {
        if (!err)
            err = ParseErr{ParseErrCode::InvalidInt, std::string(k)};
    };
    for_each_kv(text, [&](std::string_view k, std::string_view v) {
        long long n = 0;
        sawPair = true;
        if (k == "pak_schema")
        {
            sawSchema = true;
            if (parse_sv_int(v, n))
                m.schema = static_cast<int>(n);
            else
                invalid(k);
        }
        else if (k == "s2p_folded")
            m.s2p_folded = (v == "1" || v == "true");
        else if (k == "loot_body_proto")
            m.loot_body_proto = (v == "1" || v == "true");
        else if (k == "node_count")
        {
            if (parse_sv_int(v, n))
                m.node_count = n;
            else
                invalid(k);
        }
        else if (k == "file_count")
        {
            if (parse_sv_int(v, n))
                m.file_count = n;
            else
                invalid(k);
        }
        else if (k == "static_sha16")
            m.static_sha16.assign(v);
    });
    finish_pak_meta_err(err, sawPair, sawSchema);
    return m;
}

inline PakMeta parse_nola_pak_meta(std::string_view text)
{
    std::optional<ParseErr> err;
    return parse_nola_pak_meta_core(text, err);
}

inline auto parse_nola_pak_meta_expected(std::string_view text) -> std::expected<PakMeta, ParseErr>
{
    std::optional<ParseErr> err;
    PakMeta m = parse_nola_pak_meta_core(text, err);
    if (err)
        return std::unexpected(std::move(*err));
    return m;
}

inline std::string normalize_relpath(std::string_view p)
{
    std::string out;
    out.reserve(p.size());
    for (char c : p)
    {
        char x = (c == '\\') ? '/' : c;
        if (x >= 'A' && x <= 'Z')
            x = static_cast<char>(x - 'A' + 'a');
        out.push_back(x);
    }
    size_t lead = 0;
    while (lead < out.size() && out[lead] == '/')
        ++lead;
    if (lead > 0)
        out.erase(0, lead);
    return out;
}

inline std::string compute_pak_sig(const std::vector<PakEntry> &raw_entries)
{
    struct Norm
    {
        std::string rel;
        uint64_t size = 0;
        uint64_t content_xxh64 = 0;
    };
    std::vector<Norm> filtered;
    filtered.reserve(raw_entries.size());
    for (const auto &e : raw_entries)
    {
        std::string rel = normalize_relpath(e.relpath);
        if (!is_pak_ext(rel))
            continue;
        if (is_nola_self_pak(rel))
            continue;
        filtered.push_back({std::move(rel), e.size, e.content_xxh64});
    }
    if (filtered.empty())
        return "vanilla";
    std::sort(filtered.begin(), filtered.end(), [](const Norm &a, const Norm &b) {
        if (a.rel != b.rel)
            return a.rel < b.rel;
        if (a.size != b.size)
            return a.size < b.size;
        return a.content_xxh64 < b.content_xxh64;
    });
    ::nola::hash::Xxh64 h(0);
    for (const auto &f : filtered)
    {
        std::string line = f.rel + "|" + std::to_string(f.size) + "|" + ::nola::hash::hex64(f.content_xxh64) + "\n";
        h.update(line.data(), line.size());
    }
    return ::nola::hash::hex64(h.digest());
}

inline bool is_safe_table_name(std::string_view name);
inline bool is_denied(std::string_view name);

inline bool is_pak_patch_name(std::string_view relpath)
{
    std::string low = normalize_relpath(relpath);
    return low.size() >= 6 && low.compare(low.size() - 6, 6, "_p.pak") == 0;
}

inline bool pak_mount_less(std::string_view a_rel, std::string_view b_rel)
{
    const bool ap = is_pak_patch_name(a_rel);
    const bool bp = is_pak_patch_name(b_rel);
    if (ap != bp)
        return !ap;
    return normalize_relpath(a_rel) < normalize_relpath(b_rel);
}

inline std::string strip_rel_prefix(std::string_view p)
{
    std::string s(p);
    for (char &c : s)
        if (c == '\\')
            c = '/';
    size_t pos = 0;
    while (pos < s.size())
    {
        if (s[pos] == '/')
        {
            ++pos;
            continue;
        }
        if (s.compare(pos, 3, "../") == 0)
        {
            pos += 3;
            continue;
        }
        if (s.compare(pos, 2, "./") == 0)
        {
            pos += 2;
            continue;
        }
        break;
    }
    return s.substr(pos);
}

// Normalized match for the embedded NOLA metadata entry (mount prefix optional).
inline bool is_nola_pak_meta_path(std::string_view relpath)
{
    std::string low = normalize_relpath(strip_rel_prefix(relpath));
    return low == "stalker2/content/nola/pak_meta.txt" || low == "content/nola/pak_meta.txt";
}

// Metadata of the mod-delta pak (zzzzzz_Nola_zMod_P.pak, entry stalker2/content/nola/mod_pak_meta.txt).
struct ModPakMeta
{
    int schema = 0;
    bool mod_delta = false;
    std::string pak_sig;
    std::string quest_input_sha16;
    long long delta_nodes = 0;
    long long delta_factions = 0;
};

// Shared by the tolerant and strict mod pak meta parsers; see parse_nola_pak_meta_core.
inline ModPakMeta parse_nola_mod_pak_meta_core(std::string_view text, std::optional<ParseErr> &err)
{
    ModPakMeta m;
    bool sawPair = false;
    bool sawSchema = false;
    auto invalid = [&](std::string_view k) {
        if (!err)
            err = ParseErr{ParseErrCode::InvalidInt, std::string(k)};
    };
    for_each_kv(text, [&](std::string_view k, std::string_view v) {
        long long n = 0;
        sawPair = true;
        if (k == "pak_schema")
        {
            sawSchema = true;
            if (parse_sv_int(v, n))
                m.schema = static_cast<int>(n);
            else
                invalid(k);
        }
        else if (k == "mod_delta")
            m.mod_delta = (v == "1" || v == "true");
        else if (k == "pak_sig")
            m.pak_sig.assign(v);
        else if (k == "quest_input_sha16")
            m.quest_input_sha16.assign(v);
        else if (k == "delta_nodes")
        {
            if (parse_sv_int(v, n))
                m.delta_nodes = n;
            else
                invalid(k);
        }
        else if (k == "delta_factions")
        {
            if (parse_sv_int(v, n))
                m.delta_factions = n;
            else
                invalid(k);
        }
    });
    finish_pak_meta_err(err, sawPair, sawSchema);
    return m;
}

inline ModPakMeta parse_nola_mod_pak_meta(std::string_view text)
{
    std::optional<ParseErr> err;
    return parse_nola_mod_pak_meta_core(text, err);
}

inline auto parse_nola_mod_pak_meta_expected(std::string_view text) -> std::expected<ModPakMeta, ParseErr>
{
    std::optional<ParseErr> err;
    ModPakMeta m = parse_nola_mod_pak_meta_core(text, err);
    if (err)
        return std::unexpected(std::move(*err));
    return m;
}

// quest_input_sha16 written by sync_modpack.py into pack_data\<pak_sig>\pack_manifest.txt.
inline std::string parse_pack_manifest_quest_sha16(std::string_view text)
{
    std::string sha;
    for_each_kv(text, [&](std::string_view k, std::string_view v) {
        if (k == "quest_input_sha16")
            sha.assign(v);
    });
    return sha;
}

// Reason the zMod pak's metadata cannot be trusted for the active pak sig, or "" when it matches.
// A pak_sig change from an unrelated non-quest pak is still current when the modpack manifest reports
// the quest_input_sha16 the zMod pak was built from: sync_modpack.py then keeps the zMod bytes.
inline const char *mod_pak_stale_why(const ModPakMeta &m, std::string_view active_pak_sig, int expected_schema = 2,
                                     std::string_view manifest_quest_sha16 = "")
{
    if (m.schema <= 0)
        return "no_meta";
    if (m.schema < expected_schema)
        return "stale_schema";
    const std::string want = ascii_lower(active_pak_sig);
    if (want.empty() || want == "vanilla")
        return "stale_pak_sig";
    if (ascii_lower(m.pak_sig) == want)
        return "";
    if (!m.quest_input_sha16.empty() && !manifest_quest_sha16.empty() &&
        ascii_lower(m.quest_input_sha16) == ascii_lower(manifest_quest_sha16))
        return "";
    return "stale_pak_sig";
}

// True when third-party paks are mounted (pak_sig is not "vanilla") but no modpack overlay folder matches them:
// the ~mods set changed after the last sync_modpack run, or it never ran. A folder for another sig is stale too.
inline bool overlay_stale(std::string_view pak_sig, bool pack_hit)
{
    return !pack_hit && !pak_sig.empty() && pak_sig != "vanilla";
}

inline bool is_nola_mod_pak_meta_path(std::string_view relpath)
{
    std::string low = normalize_relpath(strip_rel_prefix(relpath));
    return low == "stalker2/content/nola/mod_pak_meta.txt" || low == "content/nola/mod_pak_meta.txt";
}

inline bool extract_pak_nola_target(std::string_view mount_point, std::string_view entry_path, std::string &mod_out,
                                    std::string &file_out)
{
    std::string mp = strip_rel_prefix(mount_point);
    std::string ep = strip_rel_prefix(entry_path);
    std::string full;
    if (!mp.empty())
    {
        full = mp;
        if (full.back() != '/' && !ep.empty())
            full.push_back('/');
        full += ep;
    }
    else
    {
        full = std::move(ep);
    }
    full = strip_rel_prefix(full);
    if (full.empty())
        return false;

    std::string low = ascii_lower(full);
    auto check_pair = [&](size_t m0, size_t m1, size_t f0) -> bool {
        if (m1 <= m0 || f0 >= full.size())
            return false;
        std::string_view file(full.data() + f0, full.size() - f0);
        if (file.empty() || file.find('/') != std::string_view::npos)
            return false;
        if (!is_safe_table_name(file) || is_denied(file))
            return false;
        mod_out.assign(full.data() + m0, m1 - m0);
        file_out.assign(file);
        return true;
    };

    constexpr std::string_view kModGameDataMid = "/content/gamelite/modgamedata/";
    auto match_modgamedata_rest = [&](size_t m0) -> bool {
        size_t sl1 = low.find('/', m0);
        if (sl1 == std::string::npos || sl1 == m0)
            return false;
        constexpr std::string_view kMid = "/nola/";
        if (low.compare(sl1, kMid.size(), kMid) != 0)
            return false;
        return check_pair(m0, sl1, sl1 + kMid.size());
    };

    for (std::string_view pref : {std::string_view("stalker2/content/gamelite/modgamedata/"),
                                  std::string_view("content/gamelite/modgamedata/")})
    {
        if (low.compare(0, pref.size(), pref) == 0)
            return match_modgamedata_rest(pref.size());
    }

    for (std::string_view pref : {std::string_view("stalker2/mods/"), std::string_view("mods/")})
    {
        if (low.compare(0, pref.size(), pref) == 0)
        {
            size_t p0 = pref.size();
            size_t p1 = low.find('/', p0);
            if (p1 == std::string::npos || p1 == p0)
                return false;
            if (low.compare(p1, kModGameDataMid.size(), kModGameDataMid) != 0)
                return false;
            return match_modgamedata_rest(p1 + kModGameDataMid.size());
        }
    }

    for (std::string_view pref : {std::string_view("stalker2/content/nola/"), std::string_view("nola/")})
    {
        if (low.compare(0, pref.size(), pref) == 0)
        {
            size_t m0 = pref.size();
            size_t sl1 = low.find('/', m0);
            if (sl1 == std::string::npos || sl1 == m0)
                return false;
            return check_pair(m0, sl1, sl1 + 1);
        }
    }
    return false;
}

inline bool is_safe_table_name(std::string_view name)
{
    if (name.empty())
        return false;
    if (name.find("..") != std::string_view::npos)
        return false;
    for (char c : name)
        if (c == '/' || c == '\\' || c == ':' || c == '\0')
            return false;
    return true;
}

enum class Mode
{
    Deny,
    D1Eav,
    KeyedTsv,
    LineSet,
    AppendIndexed,
    FullReplace
};

struct Schema
{
    Mode mode = Mode::FullReplace;
    int key_cols = 0;
    bool has_header = false;
};

inline Schema schema_for(std::string_view name)
{
    std::string low = ascii_lower(name);
    // Deny-listed core tables: NEVER overlaid by pack_data or mod_data.
    if (low == "flags.tsv" || low == "flags_tsv" || low == "mc_tags.tsv" || low == "mc_tags_tsv" ||
        low == "nola_runtime.tsv" || low == "nola_runtime_tsv")
        return {Mode::Deny, 0, false};

    // Mode 1: D1 EAV tables (header k1 [k2 ...] t v).
    if (low == "weapons_main.tsv" || low == "diff_weapon_mult_main.tsv" || low == "revive_heal.tsv" ||
        low == "s2u_choice.tsv" || low == "nat_classes.tsv" || low == "nat_abilities.tsv" || low == "s2u_cine.tsv" ||
        low == "s2u_actions.tsv" || low == "s2u_anomaly.tsv" || low == "s2u_destruct.tsv" || low == "s2u_wshot.tsv" ||
        low == "s2u_qevent.tsv" || low == "s2u_qdrop.tsv" || low == "revive_dot.tsv" || low == "revive_immune.tsv")
        return {Mode::D1Eav, 0, true};

    // Mode 2a: Keyed TSV (1 key col, headerless).
    if (low == "pup_armor_gen.tsv" || low == "s2u_cont.tsv" || low == "s2u_contk.tsv" || low == "s2u_equip.tsv" ||
        low == "s2u_kit.tsv" || low == "s2u_qcatch.tsv" || low == "s2u_trade.tsv" || low == "s2u_triggers.tsv" ||
        low == "s2u_lockbrk.tsv" || low == "s2u_hubs.tsv" || low == "s2u_lootsp.tsv")
        return {Mode::KeyedTsv, 1, false};

    // Mode 2b: Keyed TSV (1 key col, with header).
    if (low == "s2u_drop.tsv" || low == "s2u_qshare.tsv" || low == "s2u_detector.tsv" || low == "pup_wshot_anim.tsv" ||
        low == "pup_wreload_anim.tsv")
        return {Mode::KeyedTsv, 1, true};

    // Mode 2c: Keyed TSV (2 key cols, with header). pup_actions.tsv keys on (match, fam) so per-family
    // rows for the same montage stack instead of overwriting each other.
    // s2u_qspeaker.tsv keys on (guid, quest): one speaker guid appears once per quest that uses it.
    if (low == "pup_actions.tsv" || low == "s2u_qspeaker.tsv")
        return {Mode::KeyedTsv, 2, true};

    // Mode 2d: Keyed TSV (2 key cols, headerless).
    if (low == "qmute_client.txt" || low == "s2u_b164.tsv" || low == "s2u_qbranch.tsv" || low == "mod_meta.tsv")
        return {Mode::KeyedTsv, 2, false};

    // Mode 3: Line set.
    if (low == "s2c_skip.txt" || low == "s2u_questitems.txt")
        return {Mode::LineSet, 0, false};

    // Mode 4a: Append-indexed D1 tables.
    if (low == "loot_sids.tsv" || low == "s2u_vendor.tsv")
        return {Mode::AppendIndexed, 0, true};

    // Mode 4b: Full replace (positional / wire-indexed / multi-row tables, and safe default).
    // Explicitly covers: s2u_qitems.tsv, revive_items.tsv, s2u_artspawn.tsv, s2u_lockbehind.tsv, s2u_qobj.tsv,
    // s2u_qpick.tsv (headerless rows of three different shapes: native, ground, listen).
    return {Mode::FullReplace, 0, false};
}

inline bool is_denied(std::string_view name)
{
    return schema_for(name).mode == Mode::Deny;
}

namespace detail
{
inline std::string strip_bom_and_cr(std::string_view s)
{
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF)
    {
        s.remove_prefix(3);
    }
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        if (c != '\r')
            out.push_back(c);
    return out;
}

inline std::vector<std::string_view> split_tabs(std::string_view line)
{
    std::vector<std::string_view> c;
    size_t b = 0;
    while (true)
    {
        size_t t = line.find('\t', b);
        c.push_back(line.substr(b, t == std::string_view::npos ? std::string_view::npos : t - b));
        if (t == std::string_view::npos)
            break;
        b = t + 1;
    }
    return c;
}

inline std::string_view trim_ws(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

inline bool check_replace_directive(std::string_view patch_norm, std::string &rest_out)
{
    size_t nl = patch_norm.find('\n');
    std::string_view first = (nl == std::string_view::npos) ? patch_norm : patch_norm.substr(0, nl);
    if (trim_ws(first) == "#replace")
    {
        if (nl == std::string_view::npos)
            rest_out.clear();
        else
            rest_out.assign(patch_norm.substr(nl + 1));
        return true;
    }
    return false;
}

inline bool is_d1_header(const std::vector<std::string_view> &c)
{
    return c.size() >= 3 && c[0] == "k1" && c[c.size() - 2] == "t" && c.back() == "v";
}

inline std::string join_path_key(const std::vector<std::string> &keys)
{
    std::string out;
    for (const auto &k : keys)
    {
        out += k;
        out.push_back('\x1f');
    }
    return out;
}

inline std::string make_col_key(const std::vector<std::string_view> &cols, int key_cols)
{
    std::string k;
    for (int i = 0; i < key_cols; ++i)
    {
        if (i > 0)
            k.push_back('\x1f');
        k.append(cols[static_cast<size_t>(i)]);
    }
    return k;
}
} // namespace detail

inline std::string merge_d1_eav(std::string_view base_raw, std::string_view patch_raw)
{
    std::string patch = detail::strip_bom_and_cr(patch_raw);
    std::string repl;
    if (detail::check_replace_directive(patch, repl))
        return repl;

    std::string base = detail::strip_bom_and_cr(base_raw);

    struct EavRow
    {
        std::vector<std::string> keys;
        std::string t;
        std::string v;
        bool dead = false;
    };

    int out_kcols = 0;
    std::vector<EavRow> rows;
    std::unordered_map<std::string, size_t> idx_map;

    // Parse base
    {
        size_t pos = 0;
        bool first_line = true;
        while (pos < base.size())
        {
            size_t nl = base.find('\n', pos);
            std::string_view line(base.data() + pos, (nl == std::string::npos ? base.size() : nl) - pos);
            pos = (nl == std::string::npos) ? base.size() : nl + 1;
            if (line.empty())
                continue;
            auto c = detail::split_tabs(line);
            if (first_line)
            {
                first_line = false;
                if (detail::is_d1_header(c))
                {
                    out_kcols = static_cast<int>(c.size()) - 2;
                    continue;
                }
            }
            if (c.size() < 3)
                continue;
            int row_kcols = static_cast<int>(c.size()) - 2;
            if (row_kcols > out_kcols)
                out_kcols = row_kcols;
            std::vector<std::string> ks;
            for (int k = 0; k < row_kcols; ++k)
            {
                if (c[static_cast<size_t>(k)].empty())
                    break;
                ks.emplace_back(c[static_cast<size_t>(k)]);
            }
            if (ks.empty())
                continue;
            std::string pk = detail::join_path_key(ks);
            auto it = idx_map.find(pk);
            if (it != idx_map.end())
            {
                rows[it->second].t = std::string(c[static_cast<size_t>(row_kcols)]);
                rows[it->second].v = std::string(c[static_cast<size_t>(row_kcols) + 1]);
            }
            else
            {
                idx_map[pk] = rows.size();
                rows.push_back({std::move(ks), std::string(c[static_cast<size_t>(row_kcols)]),
                                std::string(c[static_cast<size_t>(row_kcols) + 1]), false});
            }
        }
    }

    // Apply patch
    {
        size_t pos = 0;
        while (pos < patch.size())
        {
            size_t nl = patch.find('\n', pos);
            std::string_view line(patch.data() + pos, (nl == std::string::npos ? patch.size() : nl) - pos);
            pos = (nl == std::string::npos) ? patch.size() : nl + 1;
            if (line.empty() || line[0] == '#')
                continue;
            auto c = detail::split_tabs(line);
            if (detail::is_d1_header(c))
            {
                int pkc = static_cast<int>(c.size()) - 2;
                if (pkc > out_kcols)
                    out_kcols = pkc;
                continue;
            }
            if (line[0] == '-')
            {
                std::vector<std::string> tomb;
                std::string_view first = c[0].substr(1);
                if (!first.empty())
                    tomb.emplace_back(first);
                for (size_t k = 1; k < c.size(); ++k)
                {
                    if (c[k].empty())
                        break;
                    tomb.emplace_back(c[k]);
                }
                if (tomb.empty())
                    continue;
                for (auto &r : rows)
                {
                    if (r.dead || r.keys.size() < tomb.size())
                        continue;
                    if (std::equal(tomb.begin(), tomb.end(), r.keys.begin()))
                    {
                        r.dead = true;
                        idx_map.erase(detail::join_path_key(r.keys));
                    }
                }
                continue;
            }
            if (c.size() < 3)
                continue;
            int row_kcols = static_cast<int>(c.size()) - 2;
            std::string_view t = c[static_cast<size_t>(row_kcols)];
            std::string_view v = c[static_cast<size_t>(row_kcols) + 1];
            if (t.size() != 1)
                continue;
            std::vector<std::string> ks;
            for (int k = 0; k < row_kcols; ++k)
            {
                if (c[static_cast<size_t>(k)].empty())
                    break;
                ks.emplace_back(c[static_cast<size_t>(k)]);
            }
            if (ks.empty())
                continue;
            if (static_cast<int>(ks.size()) > out_kcols)
                out_kcols = static_cast<int>(ks.size());
            std::string pk = detail::join_path_key(ks);
            auto it = idx_map.find(pk);
            if (it != idx_map.end())
            {
                rows[it->second].t = std::string(t);
                rows[it->second].v = std::string(v);
            }
            else
            {
                idx_map[pk] = rows.size();
                rows.push_back({std::move(ks), std::string(t), std::string(v), false});
            }
        }
    }

    if (out_kcols <= 0)
        return base;

    std::string out;
    out.reserve(base.size() + patch.size() + 32);
    for (int k = 1; k <= out_kcols; ++k)
    {
        out += "k" + std::to_string(k) + "\t";
    }
    out += "t\tv\n";
    for (const auto &r : rows)
    {
        if (r.dead)
            continue;
        for (int k = 0; k < out_kcols; ++k)
        {
            if (static_cast<size_t>(k) < r.keys.size())
                out += r.keys[static_cast<size_t>(k)];
            out.push_back('\t');
        }
        out += r.t;
        out.push_back('\t');
        out += r.v;
        out.push_back('\n');
    }
    return out;
}

inline std::string merge_keyed_tsv(std::string_view base_raw, std::string_view patch_raw, int key_cols, bool has_header)
{
    std::string patch = detail::strip_bom_and_cr(patch_raw);
    std::string repl;
    if (detail::check_replace_directive(patch, repl))
        return repl;

    std::string base = detail::strip_bom_and_cr(base_raw);

    struct Row
    {
        std::string key;
        std::string line;
        bool dead = false;
    };

    std::string header;
    std::vector<Row> rows;
    std::unordered_map<std::string, std::vector<size_t>> key_map;

    // Parse base
    {
        size_t pos = 0;
        bool first_line = true;
        while (pos < base.size())
        {
            size_t nl = base.find('\n', pos);
            std::string_view line(base.data() + pos, (nl == std::string::npos ? base.size() : nl) - pos);
            pos = (nl == std::string::npos) ? base.size() : nl + 1;
            if (line.empty())
                continue;
            if (first_line && has_header)
            {
                first_line = false;
                header.assign(line);
                continue;
            }
            first_line = false;
            auto c = detail::split_tabs(line);
            std::string k;
            if (static_cast<int>(c.size()) >= key_cols)
            {
                k = detail::make_col_key(c, key_cols);
                key_map[k].push_back(rows.size());
            }
            rows.push_back({std::move(k), std::string(line), false});
        }
    }

    // Apply patch
    {
        size_t pos = 0;
        bool first_patch_line = true;
        while (pos < patch.size())
        {
            size_t nl = patch.find('\n', pos);
            std::string_view line(patch.data() + pos, (nl == std::string::npos ? patch.size() : nl) - pos);
            pos = (nl == std::string::npos) ? patch.size() : nl + 1;
            if (line.empty() || line[0] == '#')
                continue;
            if (has_header && first_patch_line)
            {
                first_patch_line = false;
                if (!header.empty())
                {
                    if (line == header)
                        continue;
                    // Mixed-width header (e.g. a 7-col v2 header over a 5-col v1 header): same leading
                    // key columns means this is a header row, never data. Promote to the wider header.
                    if (line[0] != '-')
                    {
                        auto hc = detail::split_tabs(header);
                        auto lc = detail::split_tabs(line);
                        if (static_cast<int>(hc.size()) >= key_cols && static_cast<int>(lc.size()) >= key_cols &&
                            detail::make_col_key(hc, key_cols) == detail::make_col_key(lc, key_cols))
                        {
                            if (lc.size() > hc.size())
                                header.assign(line);
                            continue;
                        }
                    }
                }
                if (header.empty() && rows.empty() && line[0] != '-')
                {
                    header.assign(line);
                    continue;
                }
            }
            first_patch_line = false;
            if (line[0] == '-')
            {
                auto c = detail::split_tabs(line.substr(1));
                if (static_cast<int>(c.size()) < key_cols)
                    continue;
                std::string k = detail::make_col_key(c, key_cols);
                auto it = key_map.find(k);
                if (it != key_map.end())
                {
                    for (size_t idx : it->second)
                        rows[idx].dead = true;
                    key_map.erase(it);
                }
                continue;
            }
            auto c = detail::split_tabs(line);
            if (static_cast<int>(c.size()) < key_cols)
                continue;
            std::string k = detail::make_col_key(c, key_cols);
            auto it = key_map.find(k);
            if (it != key_map.end() && !it->second.empty())
            {
                size_t first_idx = it->second[0];
                rows[first_idx].line.assign(line);
                for (size_t j = 1; j < it->second.size(); ++j)
                    rows[it->second[j]].dead = true;
                it->second.resize(1);
            }
            else
            {
                size_t idx = rows.size();
                rows.push_back({k, std::string(line), false});
                key_map[k].push_back(idx);
            }
        }
    }

    std::string out;
    out.reserve(base.size() + patch.size() + 32);
    if (has_header && !header.empty())
    {
        out += header;
        out.push_back('\n');
    }
    for (const auto &r : rows)
    {
        if (r.dead)
            continue;
        out += r.line;
        out.push_back('\n');
    }
    return out;
}

inline std::string merge_line_set(std::string_view base_raw, std::string_view patch_raw)
{
    std::string patch = detail::strip_bom_and_cr(patch_raw);
    std::string repl;
    if (detail::check_replace_directive(patch, repl))
        return repl;

    std::string base = detail::strip_bom_and_cr(base_raw);

    std::vector<std::string> items;
    std::vector<bool> dead;
    std::unordered_map<std::string, size_t> pos_map;

    auto add_item = [&](std::string_view sv) {
        std::string s(sv);
        if (pos_map.find(s) == pos_map.end())
        {
            pos_map[s] = items.size();
            items.push_back(std::move(s));
            dead.push_back(false);
        }
    };

    // Parse base
    {
        size_t pos = 0;
        while (pos < base.size())
        {
            size_t nl = base.find('\n', pos);
            std::string_view line(base.data() + pos, (nl == std::string::npos ? base.size() : nl) - pos);
            pos = (nl == std::string::npos) ? base.size() : nl + 1;
            if (line.empty())
                continue;
            add_item(line);
        }
    }

    // Apply patch
    {
        size_t pos = 0;
        while (pos < patch.size())
        {
            size_t nl = patch.find('\n', pos);
            std::string_view line(patch.data() + pos, (nl == std::string::npos ? patch.size() : nl) - pos);
            pos = (nl == std::string::npos) ? patch.size() : nl + 1;
            if (line.empty() || line[0] == '#')
                continue;
            if (line[0] == '-')
            {
                std::string target(line.substr(1));
                auto it = pos_map.find(target);
                if (it != pos_map.end())
                {
                    dead[it->second] = true;
                    pos_map.erase(it);
                }
                continue;
            }
            add_item(line);
        }
    }

    std::string out;
    out.reserve(base.size() + patch.size() + 16);
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (dead[i])
            continue;
        out += items[i];
        out.push_back('\n');
    }
    return out;
}

inline std::string merge_append_indexed(std::string_view base_raw, std::string_view patch_raw)
{
    std::string patch = detail::strip_bom_and_cr(patch_raw);
    std::string repl;
    if (detail::check_replace_directive(patch, repl))
        return repl;

    std::string base = detail::strip_bom_and_cr(base_raw);

    std::string header;
    std::vector<std::string> rows;
    bool is_srows = false;
    size_t sn_row_idx = static_cast<size_t>(-1);
    long long max_idx = 0;
    std::unordered_set<std::string> seen_1d;

    auto parse_i_idx = [](std::string_view cell, long long &out) -> bool {
        if (cell.size() < 2 || cell[0] != 'i')
            return false;
        char *end = nullptr;
        std::string tmp(cell.substr(1));
        long long v = std::strtoll(tmp.c_str(), &end, 10);
        if (!end || *end != '\0' || v < 1)
            return false;
        out = v;
        return true;
    };

    // Parse base
    {
        size_t pos = 0;
        bool first_line = true;
        while (pos < base.size())
        {
            size_t nl = base.find('\n', pos);
            std::string_view line(base.data() + pos, (nl == std::string::npos ? base.size() : nl) - pos);
            pos = (nl == std::string::npos) ? base.size() : nl + 1;
            if (line.empty())
                continue;
            auto c = detail::split_tabs(line);
            if (first_line && detail::is_d1_header(c))
            {
                first_line = false;
                header.assign(line);
                continue;
            }
            first_line = false;
            if (c.size() >= 5 && c[0] == "srows")
            {
                is_srows = true;
                long long idx = 0;
                if (parse_i_idx(c[1], idx) && idx > max_idx)
                    max_idx = idx;
            }
            else if (c.size() >= 5 && c[0] == "sn")
            {
                is_srows = true;
                sn_row_idx = rows.size();
            }
            else if (c.size() == 3)
            {
                long long idx = 0;
                if (parse_i_idx(c[0], idx) && idx > max_idx)
                    max_idx = idx;
                seen_1d.emplace(c[2]);
            }
            rows.emplace_back(line);
        }
    }

    // Apply patch
    std::unordered_map<std::string, long long> srows_remap;
    {
        size_t pos = 0;
        while (pos < patch.size())
        {
            size_t nl = patch.find('\n', pos);
            std::string_view line(patch.data() + pos, (nl == std::string::npos ? patch.size() : nl) - pos);
            pos = (nl == std::string::npos) ? patch.size() : nl + 1;
            if (line.empty() || line[0] == '#')
                continue;
            auto c = detail::split_tabs(line);
            if (detail::is_d1_header(c))
            {
                if (header.empty())
                {
                    header.assign(line);
                }
                continue;
            }
            if (c.size() >= 5 && c[0] == "sn")
            {
                is_srows = true;
                continue; // recomputed from max_idx
            }
            if (c.size() >= 5 && c[0] == "srows")
            {
                is_srows = true;
                long long p_idx = 0;
                if (!parse_i_idx(c[1], p_idx))
                    continue;
                std::string pk(c[1]);
                auto it = srows_remap.find(pk);
                long long new_idx = 0;
                if (it != srows_remap.end())
                    new_idx = it->second;
                else
                {
                    new_idx = ++max_idx;
                    srows_remap[pk] = new_idx;
                }
                std::string rebuilt = "srows\ti" + std::to_string(new_idx);
                for (size_t j = 2; j < c.size(); ++j)
                {
                    rebuilt.push_back('\t');
                    rebuilt.append(c[j]);
                }
                rows.push_back(std::move(rebuilt));
                continue;
            }
            if (!is_srows && c.size() == 3 && c[1].size() == 1)
            {
                long long p_idx = 0;
                if (!parse_i_idx(c[0], p_idx))
                    continue;
                std::string val(c[2]);
                if (seen_1d.insert(val).second)
                {
                    long long new_idx = ++max_idx;
                    rows.push_back("i" + std::to_string(new_idx) + "\t" + std::string(c[1]) + "\t" + val);
                }
                continue;
            }
            if (!is_srows && c.size() == 1 && line[0] != '-')
            {
                std::string val(line);
                if (seen_1d.insert(val).second)
                {
                    long long new_idx = ++max_idx;
                    rows.push_back("i" + std::to_string(new_idx) + "\ts\t" + val);
                }
                continue;
            }
        }
    }

    if (is_srows && sn_row_idx != static_cast<size_t>(-1))
    {
        auto c = detail::split_tabs(rows[sn_row_idx]);
        if (c.size() >= 5)
        {
            std::string rebuilt;
            for (size_t j = 0; j + 1 < c.size(); ++j)
            {
                if (j > 0)
                    rebuilt.push_back('\t');
                rebuilt.append(c[j]);
            }
            rebuilt.push_back('\t');
            rebuilt += std::to_string(max_idx);
            rows[sn_row_idx] = std::move(rebuilt);
        }
    }

    if (header.empty() && !rows.empty())
        header = is_srows ? "k1\tk2\tk3\tt\tv" : "k1\tt\tv";

    std::string out;
    out.reserve(base.size() + patch.size() + 32);
    if (!header.empty())
    {
        out += header;
        out.push_back('\n');
    }
    for (const auto &r : rows)
    {
        out += r;
        out.push_back('\n');
    }
    return out;
}

inline std::string merge_full_replace(std::string_view base_raw, std::string_view patch_raw)
{
    std::string patch = detail::strip_bom_and_cr(patch_raw);
    std::string repl;
    if (detail::check_replace_directive(patch, repl))
        return repl;
    if (patch.empty())
        return detail::strip_bom_and_cr(base_raw);
    return patch;
}

inline bool apply_overlay(std::string_view name, std::string_view base, std::string_view patch, std::string &out)
{
    Schema s = schema_for(name);
    if (s.mode == Mode::Deny)
    {
        out.assign(base.data(), base.size());
        return false;
    }
    if (patch.empty())
    {
        out.assign(base.data(), base.size());
        return false;
    }
    switch (s.mode)
    {
    case Mode::D1Eav:
        out = merge_d1_eav(base, patch);
        return true;
    case Mode::KeyedTsv:
        out = merge_keyed_tsv(base, patch, s.key_cols, s.has_header);
        return true;
    case Mode::LineSet:
        out = merge_line_set(base, patch);
        return true;
    case Mode::AppendIndexed:
        out = merge_append_indexed(base, patch);
        return true;
    case Mode::FullReplace:
        out = merge_full_replace(base, patch);
        return true;
    case Mode::Deny:
        break;
    }
    out.assign(base.data(), base.size());
    return false;
}

// Detector radius overrides carried by an ItemPrototypes `.cfg` patch. Detector prototypes expose
// `ShowArtifactRadius` (the distance at which an artifact becomes visible) and `DetectorWorkRadius`
// (the detector's pickup/suppress radius), so a mod pak that ships `{bpatch}` blocks changes both
// without touching the shipped `s2u_detector.tsv`.
struct DetCfgOv
{
    std::string sid;
    bool hasShow = false;
    double showRad = 0.0;
    bool hasWork = false;
    double workRad = 0.0;
    // Load pass that last wrote each field (0 = `GameData`, 1 = `ModGameData`); a later pass beats an
    // earlier one whatever the pak mount order.
    int showPass = 0;
    int workPass = 0;
};

namespace detcfg_detail
{
// Matches `pat` at a path-segment boundary inside `low`; `must_end` requires it to end the path.
inline bool at_segment(const std::string &low, std::string_view pat, bool must_end)
{
    size_t p = low.find(pat);
    while (p != std::string::npos)
    {
        const bool head_ok = (p == 0 || low[p - 1] == '/');
        const bool tail_ok = !must_end || (p + pat.size() == low.size());
        if (head_ok && tail_ok)
            return true;
        p = low.find(pat, p + 1);
    }
    return false;
}

// `.../modgamedata/<plugin>/` prefix: returns the offset just past the plugin segment, or npos.
inline size_t mod_plugin_end(const std::string &low)
{
    constexpr std::string_view kMod = "modgamedata/";
    size_t p = low.find(kMod);
    while (p != std::string::npos)
    {
        if (p == 0 || low[p - 1] == '/')
        {
            const size_t b = p + kMod.size();
            const size_t e = low.find('/', b);
            if (e != std::string::npos && e > b)
                return e + 1;
        }
        p = low.find(kMod, p + 1);
    }
    return std::string::npos;
}
} // namespace detcfg_detail

// True for `ItemPrototypes*.cfg` entries at any mount depth, in either load pass:
// `.../GameData/ItemPrototypes.cfg`, `.../GameData/ItemPrototypes/<file>.cfg`, and the plugin forms
// `.../ModGameData/<Plugin>/ItemPrototypes.cfg` and `.../ModGameData/<Plugin>/ItemPrototypes/<file>.cfg`.
inline bool is_item_proto_cfg_path(std::string_view relpath)
{
    std::string low = normalize_relpath(strip_rel_prefix(relpath));
    if (low.size() <= 4 || low.compare(low.size() - 4, 4, ".cfg") != 0)
        return false;
    if (detcfg_detail::at_segment(low, "gamedata/itemprototypes.cfg", true) ||
        detcfg_detail::at_segment(low, "gamedata/itemprototypes/", false))
        return true;
    const size_t m = detcfg_detail::mod_plugin_end(low);
    if (m == std::string::npos)
        return false;
    constexpr std::string_view kFile = "itemprototypes.cfg";
    constexpr std::string_view kDir = "itemprototypes/";
    return (low.size() - m == kFile.size() && low.compare(m, kFile.size(), kFile) == 0) ||
           low.compare(m, kDir.size(), kDir) == 0;
}

// Load pass of an ItemPrototypes entry: the game reads every `GameData` file before any
// `ModGameData` file, so a plugin path is pass 1 and everything else is pass 0.
inline int det_cfg_pass(std::string_view relpath)
{
    const std::string low = normalize_relpath(strip_rel_prefix(relpath));
    return detcfg_detail::mod_plugin_end(low) != std::string::npos ? 1 : 0;
}

namespace detcfg_detail
{
// `//` starts a comment only at line start or after whitespace, so quoted asset paths inside a
// value survive; the parser never needs to understand quoting beyond that.
inline std::string_view strip_comment(std::string_view line)
{
    for (size_t i = 0; i + 1 < line.size(); ++i)
        if (line[i] == '/' && line[i + 1] == '/' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t'))
            return line.substr(0, i);
    return line;
}

inline bool number(std::string_view v, double &out)
{
    std::string s(v);
    while (!s.empty() && (s.back() == 'f' || s.back() == 'F' || s.back() == ';' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    if (s.empty())
        return false;
    char *end = nullptr;
    const double d = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(d))
        return false;
    out = d;
    return true;
}

inline bool block_open(std::string_view line, std::string &name)
{
    size_t sb = line.find("struct.begin");
    if (sb != std::string_view::npos)
    {
        std::string_view head = trim_view(line.substr(0, sb));
        size_t colon = head.find(':');
        if (colon != std::string_view::npos)
            head = trim_view(head.substr(0, colon));
        name.assign(head);
        return true;
    }
    if (line.back() != '{')
        return false;
    std::string_view head = trim_view(line.substr(0, line.size() - 1));
    if (head.empty() || head.find('=') != std::string_view::npos)
        return false;
    size_t colon = head.find(':');
    if (colon != std::string_view::npos)
        head = trim_view(head.substr(0, colon));
    name.assign(head);
    return true;
}
} // namespace detcfg_detail

// Reads the outermost block's own `SID` / `ShowArtifactRadius` / `DetectorWorkRadius` keys from an
// ItemPrototypes `.cfg` body, appending one entry per detector block. Nested `struct.begin` /
// `{ ... }` sub-blocks, `[i]` array rows and comments are skipped so a nested effect list cannot
// shadow a detector value. `SID = X` wins over the block key when both are present.
inline void parse_det_cfg(std::string_view text, std::vector<DetCfgOv> &out)
{
    int depth = 0;
    std::string block;
    std::string sid;
    bool hasShow = false, hasWork = false;
    double showRad = 0.0, workRad = 0.0;

    auto flush = [&]() {
        DetCfgOv e;
        e.sid = sid.empty() ? block : sid;
        e.hasShow = hasShow;
        e.showRad = showRad;
        e.hasWork = hasWork;
        e.workRad = workRad;
        if (!e.sid.empty() && (e.hasShow || e.hasWork))
            out.push_back(e);
        block.clear();
        sid.clear();
        hasShow = hasWork = false;
        showRad = workRad = 0.0;
    };

    size_t pos = 0;
    while (pos < text.size())
    {
        size_t nl = text.find('\n', pos);
        std::string_view line = detcfg_detail::strip_comment(
            text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
        line = trim_view(line);
        if (line.empty())
            continue;
        if (line.compare(0, 10, "struct.end") == 0)
        {
            if (depth > 0)
            {
                --depth;
                if (depth == 0)
                    flush();
            }
            continue;
        }
        std::string name;
        if (detcfg_detail::block_open(line, name))
        {
            if (depth == 0)
                block = std::move(name);
            ++depth;
            continue;
        }
        if (line == "}")
        {
            if (depth > 0)
            {
                --depth;
                if (depth == 0)
                    flush();
            }
            continue;
        }
        if (depth != 1)
            continue;
        size_t eq = line.find('=');
        if (eq == std::string_view::npos)
            continue;
        std::string_view k = trim_view(line.substr(0, eq));
        std::string_view v = trim_view(line.substr(eq + 1));
        if (k == "SID")
        {
            std::string s(v);
            if (!s.empty() && (s.front() == '\'' || s.front() == '"') && s.back() == s.front())
                s = s.substr(1, s.size() - 2);
            if (!s.empty())
                sid = std::move(s);
        }
        else if (k == "ShowArtifactRadius")
        {
            double d = 0.0;
            if (detcfg_detail::number(v, d) && d > 0.0)
            {
                hasShow = true;
                showRad = d;
            }
        }
        else if (k == "DetectorWorkRadius")
        {
            double d = 0.0;
            if (detcfg_detail::number(v, d) && d > 0.0)
            {
                hasWork = true;
                workRad = d;
            }
        }
    }
    if (!block.empty() || hasShow || hasWork)
        flush();
}

// Merges one cfg body into the accumulated override list: per field, the last cfg applied wins within
// a load pass, so callers feed files in UE5 mount order (non-`_P` paks first, then `_P`, alphabetical
// within each class) and the result matches the loader's last-write-wins behavior. `pass` comes from
// `det_cfg_pass`; a `ModGameData` value is never overwritten by a `GameData` one that mounts later.
inline void det_cfg_apply(std::vector<DetCfgOv> &acc, std::string_view text, int pass = 0)
{
    std::vector<DetCfgOv> parsed;
    parse_det_cfg(text, parsed);
    for (auto &e : parsed)
    {
        e.showPass = e.workPass = pass;
        auto it = std::find_if(acc.begin(), acc.end(), [&](const DetCfgOv &a) { return a.sid == e.sid; });
        if (it == acc.end())
        {
            acc.push_back(e);
            continue;
        }
        if (e.hasShow && (!it->hasShow || pass >= it->showPass))
        {
            it->hasShow = true;
            it->showRad = e.showRad;
            it->showPass = pass;
        }
        if (e.hasWork && (!it->hasWork || pass >= it->workPass))
        {
            it->hasWork = true;
            it->workRad = e.workRad;
            it->workPass = pass;
        }
    }
}
} // namespace x0::overlay
