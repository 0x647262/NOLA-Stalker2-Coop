#include "s2x_int.h"
#include "s2x_fr.h"
#include "nola_diag.h"
#include "nola_hash.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <random>

namespace x0::in
{
namespace
{
std::mutex g_npcBinMu;
std::string g_pendingNpcBin;
} // namespace

void set_npc_bin_blob(std::string blob)
{
    std::lock_guard<std::mutex> lk(g_npcBinMu);
    g_pendingNpcBin = std::move(blob);
}
static bool up_az(char c)
{
    return c >= 'A' && c <= 'Z';
}
static bool tag_ch(char c)
{
    return up_az(c) || (c >= '0' && c <= '9');
}
static bool lspace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}
using nola::lf_q;

std::vector<TagSpan> x1_tags(std::string_view x1)
{
    std::vector<TagSpan> v;
    size_t i = 0;
    while (i < x1.size())
    {
        if (x1[i] != '#')
        {
            ++i;
            continue;
        }
        size_t j = i + 1;
        if (j < x1.size() && up_az(x1[j]))
        {
            while (j < x1.size() && tag_ch(x1[j]))
                ++j;
            if (j < x1.size() && x1[j] == ':')
            {
                size_t pb = j + 1, pe = x1.find('#', pb);
                if (pe == std::string_view::npos)
                    pe = x1.size();
                v.push_back({x1.substr(i + 1, j - i - 1), x1.substr(pb, pe - pb), i, pe});
                i = pe;
                continue;
            }
        }
        ++i;
    }
    return v;
}
bool x1_first(std::string_view x1, std::string_view tag, std::string &out)
{
    char stackBuf[64];
    std::string heapBuf;
    std::string_view pat;
    if (tag.size() + 2 <= sizeof(stackBuf))
    {
        stackBuf[0] = '#';
        std::memcpy(stackBuf + 1, tag.data(), tag.size());
        stackBuf[1 + tag.size()] = ':';
        pat = std::string_view(stackBuf, tag.size() + 2);
    }
    else
    {
        heapBuf.reserve(tag.size() + 2);
        heapBuf += '#';
        heapBuf += tag;
        heapBuf += ':';
        pat = heapBuf;
    }
    size_t p = x1.find(pat);
    if (p == std::string_view::npos)
        return false;
    size_t b = p + pat.size(), e = x1.find('#', b);
    out.assign(x1.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b));
    return true;
}
std::string_view x1_lead(std::string_view x1)
{
    size_t p = x1.find('#');
    return x1.substr(0, p);
}
std::string x1_strip(std::string_view x1, const std::set<std::string> &tags, bool strip_lead)
{
    std::string o;
    size_t lead = x1.find('#');
    if (lead == std::string_view::npos)
        lead = x1.size();
    size_t cur = 0;
    if (strip_lead)
        cur = lead;
    for (auto &t : x1_tags(x1))
    {
        if (!tags.count(std::string(t.tag)))
            continue;
        if (t.begin > cur)
            o.append(x1.substr(cur, t.begin - cur));
        cur = std::max(cur, t.end);
    }
    if (cur < x1.size())
        o.append(x1.substr(cur));
    return o;
}
std::vector<std::string_view> split_nonempty(std::string_view s, char sep)
{
    std::vector<std::string_view> v;
    size_t b = 0;
    while (b <= s.size())
    {
        size_t e = s.find(sep, b);
        if (e == std::string_view::npos)
            e = s.size();
        if (e > b)
            v.push_back(s.substr(b, e - b));
        b = e + 1;
    }
    return v;
}

static size_t key_at(std::string_view h, std::string_view key, size_t from, size_t &after)
{
    char stackBuf[64];
    std::string heapBuf;
    std::string_view pat;
    if (key.size() + 2 <= sizeof(stackBuf))
    {
        stackBuf[0] = '"';
        std::memcpy(stackBuf + 1, key.data(), key.size());
        stackBuf[1 + key.size()] = '"';
        pat = std::string_view(stackBuf, key.size() + 2);
    }
    else
    {
        heapBuf.reserve(key.size() + 2);
        heapBuf += '"';
        heapBuf += key;
        heapBuf += '"';
        pat = heapBuf;
    }
    size_t p = from;
    while ((p = h.find(pat, p)) != std::string_view::npos)
    {
        size_t i = p + pat.size();
        while (i < h.size() && lspace(h[i]))
            ++i;
        if (i < h.size() && h[i] == ':')
        {
            ++i;
            while (i < h.size() && lspace(h[i]))
                ++i;
            after = i;
            return p;
        }
        p += 1;
    }
    return std::string_view::npos;
}

bool json_str(std::string_view head, std::string_view key, std::string &out, size_t *vb, size_t *ve)
{
    size_t from = 0, after = 0;
    while (true)
    {
        size_t p = key_at(head, key, from, after);
        if (p == std::string_view::npos)
            return false;
        if (after < head.size() && head[after] == '"')
        {
            size_t b = after + 1, e = head.find('"', b);
            if (e == std::string_view::npos)
                return false;
            out.assign(head.substr(b, e - b));
            if (vb)
                *vb = b;
            if (ve)
                *ve = e;
            return true;
        }
        from = p + 1;
    }
}
bool json_num(std::string_view head, std::string_view key, double &out)
{
    size_t from = 0, after = 0;
    while (true)
    {
        size_t p = key_at(head, key, from, after);
        if (p == std::string_view::npos)
            return false;
        size_t e = after;
        while (e < head.size() && (head[e] == '-' || (head[e] >= '0' && head[e] <= '9') || head[e] == '.' ||
                                   head[e] == 'e' || head[e] == 'E' || head[e] == '+'))
            ++e;
        if (e > after)
        {
            Val v;
            if (!lua_tonumber(head.substr(after, e - after), v))
                return false;
            out = v.num();
            return true;
        }
        from = p + 1;
    }
}
std::string_view snap_head(std::string_view t)
{
    size_t a = t.find("\"apps\"");
    if (a == std::string_view::npos)
        a = t.find("\"npcs\"");
    return t.substr(0, a);
}

static size_t skip_jstr(std::string_view t, size_t i)
{
    // i points at opening '"'; returns index right after closing '"' (or t.size()).
    size_t n = t.size();
    if (i >= n || t[i] != '"')
        return i;
    ++i;
    while (i < n)
    {
        char c = t[i];
        if (c == '\\' && i + 1 < n)
        {
            i += 2;
            continue;
        }
        if (c == '"')
            return i + 1;
        ++i;
    }
    return n;
}

bool parse_snap(std::string_view text, Snap &s)
{
    return parse_snap(text, s, nullptr, nullptr, nullptr);
}

bool parse_snap(std::string_view text, Snap &s, std::string_view *apps_slice, size_t *x1_vb, size_t *x1_ve)
{
    if (apps_slice)
        *apps_slice = {};
    Snap n;
    size_t i = 0, len = text.size();
    while (i < len && lspace(text[i]))
        ++i;
    if (i >= len || text[i] != '{')
    {
        s = std::move(n);
        return false;
    }
    ++i;
    bool hasV = false, hx = false, hy = false, hz = false;
    double vv = 0;
    while (i < len)
    {
        while (i < len && (lspace(text[i]) || text[i] == ','))
            ++i;
        if (i >= len || text[i] == '}')
            break;
        if (text[i] != '"')
            break;
        size_t kb = i + 1;
        size_t kend = skip_jstr(text, i);
        if (kend <= kb || text[kend - 1] != '"')
            break;
        std::string_view key = text.substr(kb, kend - kb - 1);
        i = kend;
        while (i < len && lspace(text[i]))
            ++i;
        if (i >= len || text[i] != ':')
            break;
        ++i;
        while (i < len && lspace(text[i]))
            ++i;
        if (i >= len)
            break;
        char ch = text[i];
        if (ch == '"')
        {
            size_t vb = i + 1;
            size_t vend = skip_jstr(text, i);
            if (vend <= vb || text[vend - 1] != '"')
                break;
            size_t ve = vend - 1;
            std::string_view val = text.substr(vb, ve - vb);
            i = vend;
            if (key == "sid")
                n.sid.assign(val);
            else if (key == "x1")
            {
                n.x1raw.assign(val);
                if (x1_vb)
                    *x1_vb = vb;
                if (x1_ve)
                    *x1_ve = ve;
            }
            else if (key == "shots")
                n.shots.assign(val);
            else if (key == "need")
                n.need.assign(val);
            else if (key == "avmesh")
                n.avmesh.assign(val);
            else if (key == "avparts")
                n.avparts.assign(val);
        }
        else if (ch == '[' || ch == '{')
        {
            size_t vb = i;
            int depth = 0;
            while (i < len)
            {
                char c2 = text[i];
                if (c2 == '"')
                {
                    i = skip_jstr(text, i);
                    continue;
                }
                if (c2 == '[' || c2 == '{')
                    ++depth;
                else if (c2 == ']' || c2 == '}')
                {
                    if (--depth == 0)
                    {
                        ++i;
                        break;
                    }
                }
                ++i;
            }
            if (key == "apps" && apps_slice)
                *apps_slice = text.substr(vb, i - vb);
        }
        else
        {
            size_t vb = i;
            while (i < len && text[i] != ',' && text[i] != '}' && !lspace(text[i]))
                ++i;
            std::string_view tok = text.substr(vb, i - vb);
            auto parse_num = [&](double &out) -> bool {
                Val v;
                if (!lua_tonumber(tok, v))
                    return false;
                out = v.num();
                return true;
            };
            if (key == "v")
            {
                if (parse_num(vv))
                    hasV = true;
            }
            else if (key == "t")
            {
                double d;
                if (parse_num(d))
                    n.t = d;
            }
            else if (key == "x")
            {
                if (parse_num(n.x))
                    hx = true;
            }
            else if (key == "y")
            {
                if (parse_num(n.y))
                    hy = true;
            }
            else if (key == "z")
            {
                if (parse_num(n.z))
                    hz = true;
            }
            else if (key == "vx")
            {
                double d;
                if (parse_num(d))
                    n.vx = d;
            }
            else if (key == "vy")
            {
                double d;
                if (parse_num(d))
                    n.vy = d;
            }
            else if (key == "yaw")
            {
                double d;
                if (parse_num(d))
                    n.yaw = d;
            }
            else if (key == "pt")
            {
                if (parse_num(n.pt))
                    n.has_pt = true;
            }
            else if (key == "gt")
            {
                double d;
                if (parse_num(d))
                    n.gt = d;
            }
            else if (key == "wt")
            {
                double d;
                if (parse_num(d))
                    n.wt = d;
            }
            else if (key == "wx")
            {
                double d;
                if (parse_num(d))
                    n.wx = (int)d;
            }
            else if (key == "pid")
            {
                double d;
                if (parse_num(d))
                    n.pid = (int)d;
            }
        }
    }
    n.v = hasV ? (int)vv : -1;
    n.ok = hasV && vv == 2;
    n.x1 = n.x1raw;
    n.has_pos = hx && hy && hz;
    s = std::move(n);
    return s.ok;
}

std::vector<App> parse_apps_slice(std::string_view r)
{
    std::vector<App> v;
    if (r.size() <= 2)
        return v;
    static constexpr std::string_view pats[5] = {"\"a\":", "\"mesh\":", "\"parts\":", "\"mats\":", "\"statics\":"};
    size_t i = 0;
    while ((i = r.find("{\"a\":", i)) != std::string_view::npos)
    {
        size_t c = i + 1;
        std::string_view val[5];
        bool ok = true;
        for (int k = 0; k < 5 && ok; ++k)
        {
            std::string_view pat = pats[k];
            if (c + pat.size() > r.size() || r.compare(c, pat.size(), pat) != 0)
            {
                ok = false;
                break;
            }
            c += pat.size();
            while (c < r.size() && lspace(r[c]))
                ++c;
            if (c >= r.size() || r[c] != '"')
            {
                ok = false;
                break;
            }
            size_t endq = skip_jstr(r, c);
            if (endq <= c + 1 || r[endq - 1] != '"')
            {
                ok = false;
                break;
            }
            val[k] = r.substr(c + 1, endq - c - 2);
            c = endq;
            if (k < 4)
            {
                if (c >= r.size() || r[c] != ',')
                {
                    ok = false;
                    break;
                }
                ++c;
                while (c < r.size() && lspace(r[c]))
                    ++c;
            }
            else if (c >= r.size() || r[c] != '}')
                ok = false;
        }
        if (ok)
        {
            v.push_back({std::string(val[0]), std::string(val[1]), std::string(val[2]), std::string(val[3]),
                         std::string(val[4])});
            i = c + 1;
        }
        else
            ++i;
    }
    return v;
}

std::vector<App> parse_apps(std::string_view t)
{
    size_t pa = t.find("\"apps\"");
    size_t pn = t.find("\"npcs\"");
    if (pn == std::string_view::npos)
        pn = t.size();
    if (pa == std::string_view::npos || pa >= pn)
        return {};
    return parse_apps_slice(t.substr(pa, pn - pa));
}

uint32_t djb2(std::string_view s)
{
    uint32_t h = 5381;
    for (unsigned char c : s)
        h = h * 33u + c;
    return h;
}
std::string hash_hex(std::string_view s)
{
    char b[16];
    std::snprintf(b, sizeof b, "%08x", djb2(s));
    return b;
}

bool nr_tag(std::string_view t, bool nrdoor)
{
    static const char *k[] = {"J", "QN", "QI", "T", "G", "W", "U", "Y", "DR", "IDR", "IDU"};
    for (auto *x : k)
        if (t == x)
            return true;
    static const char *mc[] = {"UR", "YR", "GR"};
    for (auto *x : mc)
        if (t == x)
            return true;
    return nrdoor && t == "O";
}

static bool hexrun(std::string_view s, size_t &i)
{
    size_t b = i;
    while (i < s.size() &&
           ((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
        ++i;
    return i > b;
}
static bool digrun(std::string_view s, size_t &i)
{
    size_t b = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9')
        ++i;
    return i > b;
}
static bool match_hexdot(std::string_view x1, std::string_view pfx, std::string &hx, std::string &num)
{
    size_t p = 0;
    while ((p = x1.find(pfx, p)) != std::string_view::npos)
    {
        size_t i = p + pfx.size(), hb = i;
        if (hexrun(x1, i) && i < x1.size() && x1[i] == '.')
        {
            size_t he = i;
            ++i;
            size_t nb = i;
            if (digrun(x1, i))
            {
                hx.assign(x1.substr(hb, he - hb));
                num.assign(x1.substr(nb, i - nb));
                return true;
            }
        }
        ++p;
    }
    return false;
}
static std::string cut(const std::string &s, size_t n)
{
    return s.size() <= n ? s : s.substr(0, n);
}

bool NetRel::sess(const std::string *peer_id)
{
    bool same = (peer_id == nullptr && !has_pid) || (peer_id && has_pid && *peer_id == this->pid);
    if (!same)
    {
        if (has_pid && logs)
        {
            char b[200];
            std::snprintf(b, sizeof b, "net.rel_reset pend=%d seen=%d why=peer_new_session", (int)p.size(),
                          (int)seen.size());
            logs->push_back(b);
        }
        has_pid = peer_id != nullptr;
        this->pid = peer_id ? *peer_id : std::string();
        p.clear();
        q.clear();
        seen.clear();
        hold.clear();
        ack = 0;
        acked = false;
        ack_out.clear();
        has_raw = false;
        merged_is_raw = false;
        raw.clear();
        merged.clear();
        as_ka_at = -1e9;
    }
    return peer_id != nullptr;
}

std::string NetRel::x1in(const std::string &x1, double now, const std::string *peer_id, bool peer_ok,
                         const std::string &my_nonce, double hold_s, double seen_s, bool nrdoor)
{
    if (!peer_ok)
        return x1;
    if (!inited)
    {
        inited = true;
        s.at = now;
    }
    if (!sess(peer_id))
        return x1;
    if (has_raw && raw == x1 && now < raw_t)
        return merged_is_raw ? raw : merged;
    if (!has_raw || raw != x1)
    {
        std::string kbuf;
        for (auto &t : x1_tags(x1))
            if (nr_tag(t.tag, nrdoor))
                for (auto e : split_nonempty(t.pay, '|'))
                {
                    kbuf.clear();
                    kbuf.reserve(t.tag.size() + 1 + e.size());
                    kbuf.append(t.tag);
                    kbuf.push_back('=');
                    kbuf.append(e);
                    seen[kbuf] = now;
                }
        std::string rs;
        if (x1_first(x1, "RS", rs))
        {
            for (auto kv : split_nonempty(rs, '`'))
            {
                if (seen.count(kv))
                    ++s.dup;
                else
                {
                    kbuf.assign(kv);
                    seen[kbuf] = now;
                    hold.push_back({kbuf, now});
                    ++s.rin;
                    if (s.rin <= 20 && logs)
                        logs->push_back("net.rel_recover item=" + lf_q(cut(kbuf, 160)));
                }
            }
        }
        std::string nc, nn;
        if (match_hexdot(x1, "#AS:", nc, nn))
        {
            ack_out.clear();
            ack_out.reserve(4 + nc.size() + 1 + nn.size());
            ack_out.append("#AK:");
            ack_out.append(nc);
            ack_out.push_back('.');
            ack_out.append(nn);
        }
        std::string mc, mn;
        if (match_hexdot(x1, "#AK:", mc, mn) && mc == my_nonce)
        {
            acked = true;
            Val v;
            int64_t a = lua_tonumber(mn, v) ? v.integer() : 0;
            ack = std::max(ack, a);
        }
        if (now - prune_at >= 5)
        {
            prune_at = now;
            for (auto it = seen.begin(); it != seen.end();)
                if (now - it->second > seen_s)
                    it = seen.erase(it);
                else
                    ++it;
        }
    }
    has_raw = true;
    raw = x1;
    raw_t = now + 0.5;
    if (hold.empty())
    {
        merged.clear();
        merged_is_raw = true;
        return x1;
    }
    std::vector<std::string> order;
    nola::StrMap<std::vector<std::string>> add;
    std::vector<Hold> keep;
    keep.reserve(hold.size());
    for (auto &h : hold)
    {
        if (now - h.at < hold_s)
        {
            size_t eq = h.k.find('=');
            bool ok = eq != std::string::npos && eq > 0 && up_az(h.k[0]) && eq + 1 < h.k.size();
            for (size_t j = 1; ok && j < eq; ++j)
                if (!tag_ch(h.k[j]))
                    ok = false;
            if (ok)
            {
                std::string_view tag_sv(h.k.data(), eq);
                auto ait = add.find(tag_sv);
                if (ait == add.end())
                {
                    auto [ins_it, _] = add.emplace(std::string(tag_sv), std::vector<std::string>{});
                    ait = ins_it;
                    order.push_back(ins_it->first);
                }
                ait->second.push_back(h.k.substr(eq + 1));
            }
            keep.push_back(std::move(h));
        }
    }
    hold = std::move(keep);
    if (order.empty())
    {
        merged.clear();
        merged_is_raw = true;
        return x1;
    }
    struct Ins
    {
        size_t pos;
        size_t ord_i;
    };
    std::vector<std::string> lists(order.size());
    std::vector<Ins> inserts;
    std::vector<size_t> appends;
    size_t extra = 0;
    std::string pat;
    for (size_t oi = 0; oi < order.size(); ++oi)
    {
        const std::string &tag = order[oi];
        const auto &items = add[tag];
        size_t lsz = items.size() ? items.size() - 1 : 0;
        for (const auto &it : items)
            lsz += it.size();
        lists[oi].reserve(lsz);
        for (size_t j = 0; j < items.size(); ++j)
        {
            if (j)
                lists[oi].push_back('|');
            lists[oi].append(items[j]);
        }
        pat.clear();
        pat.reserve(tag.size() + 2);
        pat.push_back('#');
        pat.append(tag);
        pat.push_back(':');
        size_t b = x1.find(pat);
        if (b != std::string::npos)
        {
            inserts.push_back({b + pat.size(), oi});
            extra += lists[oi].size() + 1;
        }
        else
        {
            appends.push_back(oi);
            extra += pat.size() + lists[oi].size();
        }
    }
    std::sort(inserts.begin(), inserts.end(), [](const Ins &a, const Ins &b) { return a.pos < b.pos; });
    std::string out;
    out.reserve(x1.size() + extra);
    size_t cur = 0;
    for (const auto &ins_e : inserts)
    {
        if (ins_e.pos > cur)
            out.append(x1, cur, ins_e.pos - cur);
        out.append(lists[ins_e.ord_i]);
        out.push_back('|');
        cur = ins_e.pos;
    }
    if (cur < x1.size())
        out.append(x1, cur, x1.size() - cur);
    for (size_t oi : appends)
    {
        out.push_back('#');
        out.append(order[oi]);
        out.push_back(':');
        out.append(lists[oi]);
    }
    merged = out;
    merged_is_raw = false;
    return out;
}

std::string NetRel::out(const std::string &sx, double now, const std::string &remote_x1, const std::string *peer_id,
                        bool peer_ok, const std::string &my_nonce, double mx, int per, double hold_s, double seen_s,
                        bool nrdoor)
{
    if (!inited)
    {
        inited = true;
        s.at = now;
    }
    x1in(remote_x1, now, peer_id, peer_ok, my_nonce, hold_s, seen_s, nrdoor);
    bool known = sess(peer_id);
    std::vector<TagSpan> sx_tags;
    bool parsed_sx = false;
    bool has_nr = false;
    if (known)
    {
        sx_tags = x1_tags(sx);
        parsed_sx = true;
        for (const auto &t : sx_tags)
        {
            if (nr_tag(t.tag, nrdoor))
            {
                has_nr = true;
                break;
            }
        }
    }
    const bool need_n = has_nr || !p.empty() || (!acked && (n == 0 || now - as_ka_at >= 1.0));
    if (need_n)
    {
        ++n;
        as_ka_at = now;
    }
    for (auto &[k, qq] : p)
        if (qq.run && !qq.done && ack >= qq.n0)
        {
            qq.done = true;
            qq.run = false;
        }
    std::string kbuf;
    if (known)
    {
        for (auto &t : sx_tags)
        {
            if (!nr_tag(t.tag, nrdoor))
                continue;
            for (auto e : split_nonempty(t.pay, '|'))
            {
                if (e.find('`') != std::string_view::npos)
                    continue;
                kbuf.clear();
                kbuf.reserve(t.tag.size() + 1 + e.size());
                kbuf.append(t.tag);
                kbuf.push_back('=');
                kbuf.append(e);
                auto [it, inserted] = p.try_emplace(kbuf);
                if (inserted)
                {
                    ++ins;
                    Q &nq = it->second;
                    nq.k = it->first;
                    nq.at = now;
                    nq.o = ins;
                }
                it->second.cur_n = n;
            }
        }
    }
    std::vector<std::pair<int64_t, std::string>> join;
    std::vector<std::pair<int64_t, std::string>> expired;
    for (auto it = p.begin(); it != p.end();)
    {
        Q &qq = it->second;
        if (qq.done)
        {
            if (qq.cur_n != n)
            {
                it = p.erase(it);
                continue;
            }
        }
        else if (now - qq.at > mx)
        {
            ++s.gone;
            if (logs)
                expired.emplace_back(qq.o, it->first);
            it = p.erase(it);
            continue;
        }
        else if (qq.cur_n != n && !qq.inq && acked)
            join.emplace_back(qq.o, it->first);
        ++it;
    }
    if (!expired.empty())
    {
        std::sort(expired.begin(), expired.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        std::string mxs = lua_num_str_or_int(mx);
        for (const auto &[eo, ek] : expired)
            logs->push_back("net.rel_drop why=ack_timeout timeout_s=" + mxs + " item=" + lf_q(cut(ek, 160)));
    }
    if (!join.empty())
    {
        std::sort(join.begin(), join.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (auto &[qo, k] : join)
        {
            p[k].inq = true;
            q.emplace_back(std::move(k), qo);
        }
    }
    std::vector<std::string> t;
    size_t len = 0;
    if (peer_ok)
    {
        std::vector<std::pair<std::string, int64_t>> keepq;
        keepq.reserve(q.size());
        bool full = false;
        for (auto &[k, qo] : q)
        {
            auto it = p.find(k);
            if (it == p.end() || it->second.o != qo || it->second.done)
                continue;
            if ((int)t.size() >= per || (!t.empty() && len + k.size() > 3000))
                full = true;
            if (!full)
            {
                t.push_back(k);
                len += k.size() + 1;
                it->second.inc = true;
                if (!it->second.rs)
                {
                    it->second.rs = true;
                    ++s.rs;
                    if (s.rs <= 20 && logs)
                        logs->push_back("net.rel_resend item=" + lf_q(cut(k, 160)));
                }
            }
            keepq.emplace_back(std::move(k), qo);
        }
        q = std::move(keepq);
    }
    std::string outs;
    if (!q.empty())
    {
        std::vector<std::string_view> blocked;
        for (const auto &[k, qo] : q)
        {
            size_t eq = k.find('=');
            std::string_view tg = eq == std::string::npos ? std::string_view("?") : std::string_view(k.data(), eq);
            if (std::find(blocked.begin(), blocked.end(), tg) == blocked.end())
                blocked.push_back(tg);
        }
        auto is_blocked = [&](std::string_view tg) {
            return std::find(blocked.begin(), blocked.end(), tg) != blocked.end();
        };
        std::vector<std::pair<int64_t, std::string>> late;
        if (!parsed_sx)
        {
            sx_tags = x1_tags(sx);
            parsed_sx = true;
        }
        outs.reserve(sx.size() + len + 64);
        size_t c = 0;
        for (auto &ts : sx_tags)
        {
            if (!(is_blocked(ts.tag) && nr_tag(ts.tag, nrdoor)))
                continue;
            outs.append(sx, c, ts.begin - c);
            outs.push_back('#');
            outs.append(ts.tag);
            outs.push_back(':');
            bool first_kept = true;
            for (auto e : split_nonempty(ts.pay, '|'))
            {
                kbuf.clear();
                kbuf.reserve(ts.tag.size() + 1 + e.size());
                kbuf.append(ts.tag);
                kbuf.push_back('=');
                kbuf.append(e);
                auto it = p.find(kbuf);
                if (it != p.end() && !it->second.done)
                {
                    it->second.cur_n = 0;
                    if (!it->second.inq)
                    {
                        it->second.inq = true;
                        late.emplace_back(it->second.o, kbuf);
                    }
                }
                else
                {
                    if (!first_kept)
                        outs.push_back('|');
                    first_kept = false;
                    outs.append(e);
                }
            }
            c = ts.end;
        }
        outs.append(sx, c, sx.size() - c);
        if (!late.empty())
        {
            std::sort(late.begin(), late.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            for (auto &[lo, lk] : late)
                q.emplace_back(std::move(lk), lo);
        }
    }
    else
    {
        outs.reserve(sx.size() + len + 48 + my_nonce.size() + ack_out.size());
        outs.append(sx);
    }
    for (auto &[k, qq] : p)
    {
        if (qq.done)
            continue;
        if (peer_ok && (qq.cur_n == n || qq.inc))
        {
            if (!qq.run)
            {
                qq.run = true;
                qq.n0 = n;
            }
        }
        else
            qq.run = false;
        qq.inc = false;
    }
    if (!t.empty())
    {
        outs.append("#RS:");
        for (size_t j = 0; j < t.size(); ++j)
        {
            if (j)
                outs.push_back('`');
            outs.append(t[j]);
        }
    }
    if (now - s.at >= 10)
    {
        int np = 0;
        for (auto &[k, qq] : p)
            if (!qq.done)
                ++np;
        if ((s.rs + s.rin + s.dup + s.gone > 0 || np > 0) && logs)
        {
            char b[300];
            std::snprintf(b, sizeof b,
                          "net.rel10 pend=%d resend=%d rx_recover=%d dup=%d drop=%d ack_rx=%lld ack_tx=%lld", np, s.rs,
                          s.rin, s.dup, s.gone, (long long)ack, (long long)n);
            logs->push_back(b);
        }
        s = S{};
        s.at = now;
    }
    outs.append("#AS:");
    outs.append(my_nonce);
    outs.push_back('.');
    char nb[32];
    int nl = std::snprintf(nb, sizeof nb, "%lld", (long long)n);
    if (nl > 0)
        outs.append(nb, (size_t)nl);
    outs.append(ack_out);
    return outs;
}

namespace
{
using NetProbeFn = bool (*)(int view, double *last_rx_age, bool *sx_busy);
std::atomic<NetProbeFn> g_netProbe{nullptr};
using LanesProbeFn = bool (*)(int view);
std::atomic<LanesProbeFn> g_lanesProbe{nullptr};
using IwProbeFn = bool (*)(int view, bool *loading);
std::atomic<IwProbeFn> g_iwProbe{nullptr};

struct PeerAux
{
    bool has_tick = false;
    double last_tick = 0.0;
};

struct PeerAuxStore
{
    std::mutex mu;
    std::unordered_map<const PeerMirror *, PeerAux> map;
    static std::atomic<int> &life_state()
    {
        static std::atomic<int> a{0}; // 0=uninit, 1=alive, 2=destroyed
        return a;
    }
    PeerAuxStore()
    {
        life_state().store(1, std::memory_order_release);
    }
    ~PeerAuxStore()
    {
        life_state().store(2, std::memory_order_release);
    }
};

PeerAuxStore &peer_aux_store()
{
    static PeerAuxStore s;
    return s;
}

int view_of_peer_mirror(const PeerMirror *pm)
{
    const Bridge &b = bridge();
    for (int i = 0; i < kMaxClients; ++i)
        if (&b.vw[(size_t)i].peer == pm)
            return i;
    return 0;
}
} // namespace

void PeerMirror::on_bye(double now, const std::string &sid, bool real)
{
    if (real)
    {
        bye_has = true;
        bye_sid = sid;
    }
    if (p.state == Peer::up)
    {
        p.state = Peer::silent;
        p.silent_at = now;
    }
    if (p.state == Peer::silent && !p.left)
    {
        p.left = true;
        p.bye = real;
        p.left_at = now;
        ++p.lefts;
    }
    p.local = false;
}

void PeerMirror::on_local_end(double now)
{
    if (p.state == Peer::up)
    {
        p.state = Peer::silent;
        p.silent_at = now;
    }
    if (p.state == Peer::silent && !p.left)
    {
        p.left = true;
        p.bye = false;
        p.left_at = now;
        ++p.lefts;
    }
    p.local = p.left;
    p.id.clear();
}

void PeerMirror::update(const Snap &sn, double now, double silent_s, double left_s, const std::string &my_nonce)
{
    // The loading flag rides on the peer's header; the net side reports it per view before the freshness check.
    if (IwProbeFn iwp = g_iwProbe.load(std::memory_order_acquire))
    {
        bool loading = false;
        iw_loading = iwp(view_of_peer_mirror(this), &loading) && loading;
    }
    double dt = 0.0;
    if (PeerAuxStore::life_state().load(std::memory_order_acquire) != 2)
    {
        auto &ps = peer_aux_store();
        std::lock_guard<std::mutex> lk(ps.mu);
        PeerAux &ax = ps.map[this];
        if (ax.has_tick)
            dt = now - ax.last_tick;
        ax.has_tick = true;
        ax.last_tick = now;
    }
    const bool bye_hit = bye_has && sn.sid == bye_sid;
    bool fresh = sn.recv >= 0 && (now - sn.recv) < silent_s && !bye_hit;
    if (!fresh)
    {
        if (p.state == Peer::up && !bye_hit)
        {
            double rx_age = -1.0;
            bool sx_busy = false;
            NetProbeFn probe = g_netProbe.load(std::memory_order_acquire);
            const bool probed = probe && probe(view_of_peer_mirror(this), &rx_age, &sx_busy);
            const bool transport_alive = probed && ((rx_age >= 0.0 && rx_age < silent_s) || sx_busy);
            const bool local_stall = (dt > silent_s * 0.5);
            if (transport_alive || local_stall)
                return;
            p.state = Peer::silent;
            p.silent_at = now;
        }
        if (p.state == Peer::silent && !p.left && left_s > 0 && now - p.silent_at >= left_s)
        {
            p.left = true;
            p.bye = false;
            p.local = false;
            p.left_at = now;
            ++p.lefts;
        }
        return;
    }
    p.left = false;
    p.bye = false;
    p.local = false;
    p.pid = sn.pid;
    if (!p.live)
    {
        if (!has_first)
        {
            has_first = true;
            first_is_t = sn.t >= 0;
            first_t = sn.t;
            p.live = false;
        }
        else if ((sn.t >= 0) != first_is_t || (first_is_t && sn.t != first_t))
            p.live = true;
    }
    std::string h;
    std::string role, mod, core, diff, nonce;
    bool hasH = false;
    if (x1_first(sn.x1raw, "H", h))
    {
        auto f = split(h, ',', true);
        if (f.size() == 5)
        {
            role = f[0];
            mod = f[1];
            core = f[2];
            diff = f[3];
            nonce = f[4];
            hasH = true;
        }
    }
    std::string id = sn.sid + "/" + (hasH ? nonce : std::string("nil"));
    if (p.state != Peer::up)
    {
        p.state = Peer::up;
        ++p.ups;
    }
    if (id != p.id)
    {
        p.id = id;
        p.sid = sn.sid;
        p.nonce = nonce;
        p.role = role;
        p.mod = mod;
        p.core = core;
        p.diff = diff;
        ++p.sessions;
        p.loopback = hasH && nonce == my_nonce;
    }
}

std::string lua_num_str_or_int(double v)
{
    if (std::floor(v) == v && std::fabs(v) < 1e15)
        return std::to_string((long long)v);
    return lua_num_str(v);
}

static std::string new_nonce()
{
    std::random_device rd;
    unsigned r = 1 + rd() % 0xFFFFFu;
    char b[32];
    std::snprintf(b, sizeof b, "%x%x", (unsigned)(std::time(nullptr) % 0xFFFFFF), r);
    return b;
}

Bridge &bridge()
{
    static Bridge b;
    static const bool seeded = [] {
        b.nonce = new_nonce();
        return true;
    }();
    (void)seeded;
    return b;
}

Cfg bridge_cfg()
{
    static const Flag f_netrel{"netrel", (int64_t)0}, f_nrdoor{"nrdoor", (int64_t)0}, f_netrelmax{"netrelmax", 120.0},
        f_netrelper{"netrelper", (int64_t)40}, f_netrelhold{"netrelhold", 6.0}, f_netrelseen{"netrelseen", 300.0},
        f_peersilent{"peersilent", 5.0}, f_netlockkeep{"netlockkeep", 0.0}, f_peerleft{"peerleft", 60.0},
        f_peerbye{"peerbye", (int64_t)1}, f_appsper{"appsper", (int64_t)2};
    Cfg c;
    c.netrel = f_netrel.i() == 1;
    c.nrdoor = f_nrdoor.i() == 1;
    c.netrelmax = f_netrelmax.d();
    c.netrelper = (int)f_netrelper.i();
    c.netrelhold = f_netrelhold.d();
    c.netrelseen = f_netrelseen.d();
    c.peersilent = f_peersilent.d();
    c.netlockkeep = f_netlockkeep.d();
    c.peerleft = f_peerleft.d();
    c.peerbye = f_peerbye.i() == 1;
    c.iostamp = x0::fi("iostamp", 1) == 1;
    c.appsper = (int)f_appsper.i();
    return c;
}

bool owner_ported(std::string_view tag)
{
    auto &B = bridge();
    for (auto &o : B.own)
        if (o.tag == tag)
            return port(o.m);
    for (auto &o : B.ownv)
        if (o.tag == tag)
            return port(o.m);
    return false;
}

int Bridge::views_n() const
{
    return ros.on ? std::clamp(ros.max, 1, kMaxClients) : 1;
}

bool Bridge::hub_host() const
{
    return ros.on && is_host();
}

int Bridge::view_pid(int v) const
{
    if (v < 0 || v >= kMaxClients)
        return -1;
    if (is_host())
        return v + 1;
    if (v == 0)
        return 0;
    return vw[(size_t)v].snap.ok ? vw[(size_t)v].snap.pid : -1;
}

void Bridge::roster_step(double t)
{
    if (!mbox.roster)
        return;
    Roster r;
    if (!mbox.roster(r))
        r = Roster{};
    std::lock_guard<std::mutex> g(mu);
    bool changed = r.on != ros.on || r.max != ros.max || r.you != ros.you || r.full != ros.full || r.seq != ros.seq;
    int was = views_n();
    ros = std::move(r);
    int nv = views_n();
    for (int v = nv; v < was; ++v)
    {
        vw[(size_t)v] = View{};
        logs.push_back("bridge.view_close view=" + std::to_string(v) + " views=" + std::to_string(nv));
    }
    if (changed && ros.on)
    {
        std::string pl;
        for (auto &e : ros.peers)
            pl += (pl.empty() ? "" : ",") + std::to_string(e.pid) + ":" + e.st;
        char b[200];
        std::snprintf(b, sizeof b, "bridge.roster mode=%s pid=%d max=%d full=%d seq=%llu peers=%s",
                      is_host() ? "hub_host" : "client", is_host() ? 0 : ros.you, ros.max, (int)ros.full,
                      (unsigned long long)ros.seq, pl.empty() ? "none" : pl.c_str());
        logs.push_back(b);
    }
    (void)t;
}

std::string Bridge::personal(int v) const
{
    std::string o;
    if (v < 0 || v >= kMaxClients)
        return o;
    for (auto &p : ownv)
        if (p.has[(size_t)v] && port(p.m))
            o += p.cache[(size_t)v];
    return o;
}

std::string Bridge::wire_top_tags(double t, size_t n)
{
    std::lock_guard<std::mutex> g(mu);
    const double dt = std::max(t - wireWinAt, 1.0);
    std::vector<std::pair<double, std::string>> rows;
    for (const auto &o : own)
        if (o.wireBytes > o.wireBytesWin)
            rows.emplace_back((double)(o.wireBytes - o.wireBytesWin) / dt, o.tag);
    for (const auto &p : ownv)
        if (p.wireBytes > p.wireBytesWin)
            rows.emplace_back((double)(p.wireBytes - p.wireBytesWin) / dt, p.tag);
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::string out;
    for (size_t i = 0; i < rows.size() && i < n; ++i)
    {
        char b[96];
        std::snprintf(b, sizeof b, "%s%s:%.0fB/s", i ? "," : "", rows[i].second.c_str(), rows[i].first);
        out += b;
    }
    return out;
}

void Bridge::wire_window_rotate(double t)
{
    std::lock_guard<std::mutex> g(mu);
    for (auto &o : own)
        o.wireBytesWin = o.wireBytes;
    for (auto &p : ownv)
        p.wireBytesWin = p.wireBytes;
    wireWinAt = t;
}

namespace
{
constexpr double kSlowKeyGap = 5.0; // 5.0 s keyframe interval (matching HC)
constexpr double kSlowPulse = 0.07; // 70 ms emit burst (~2 ticks at 30 Hz)

double slow_key_phase(std::string_view tag)
{
    if (tag == "QB")
        return 1.3;
    if (tag == "EV")
        return 2.7;
    if (tag == "IDS")
        return 3.9;
    if (tag == "QO")
        return 4.3;
    return 0.0;
}

double slow_prod_ttl(std::string_view tag)
{
    // Ultra-slow tags (4 Hz):
    // - HC intentionally excluded: Session::outHc() self-omits ({} on omit ticks, ~1 KB keyframe on 1 tick);
    //   caching HC for 250 ms would re-emit the 1 KB keyframe ~7-8x in a row.
    // - MH intentionally excluded: Session::outManifestDetail() uses 200 ms burst windows; caching for 250 ms
    //   would hold a burst payload past its window or miss burst transitions.
    // - QB intentionally excluded: self-omitting producer + urgent io_urgent("qb_pick"); caching would re-emit
    //   omitted payloads and delay urgent quest-branch picks.
    if (tag == "QI")
        return 0.250;
    // Slow metadata tags (10 Hz):
    // - CR intentionally excluded: NTP-style clock RTT reply; caching delays t3 after t2 was stamped,
    //   inflating RTT by up to 100 ms and skewing clock offset by up to 50 ms.
    // - SS intentionally excluded: shared-stash lock handshake uses io_urgent("vault") and needs full 30 Hz
    //   responsiveness without 100 ms cache lag.
    // - HLD intentionally excluded: urgent host-load-begin signal; caching delays client load-screen gating.
    // - AR intentionally excluded: low-latency reload/action signal must not be delayed by 100 ms cache.
    if (tag == "EV" || tag == "IDS" || tag == "QO" || tag == "B" || tag == "CL" || tag == "AL" || tag == "FH" ||
        tag == "HM" || tag == "QD" || tag == "QF" || tag == "QH" || tag == "SB")
        return 0.100;
    return 0.0;
}

bool is_slow_omit_tag(std::string_view tag)
{
    // Verified latch-safe AND not in nr_tag (NetRel):
    // - EV:  s2m_quest.cpp ignores absent EV.
    // - QB:  s2m_quest_x0.cpp + s2m_quest.cpp ignore absent QB.
    // - IDS: s2m_items_drop.inc returns immediately when IDS is absent.
    // - QO:  s2m_world.cpp handles absent QO cleanly.
    // MH is intentionally NOT omitted because Session::outManifestDetail() already
    // self-throttles to 0.20 s bursts every 30 s, and #MH is first dropped under MTU pressure.
    // QI is intentionally NOT omitted because it is in nr_tag() (NetRel); omitting it
    // before NetRel triggers spurious #RS: resends on every emit and 2.5 s keyframe.
    return tag == "EV" || tag == "QB" || tag == "IDS" || tag == "QO";
}

struct SlowEmitSlot
{
    std::string lastSent;
    double lastSentAt = -1e9;
    double nextKeyAt = -1e9;
    double pulseUntil = -1e9;
    std::string forceKey;
};

struct SlowTagState
{
    double prodAt = -1e9;
    bool prodHubv = false;
    int prodNvh = 0;
    std::string prodPeerKey;
    std::array<SlowEmitSlot, kMaxClients> emit;
};

struct SlowBridge
{
    std::string sid;
    std::string nonce;
    const void *ownFirst = nullptr;
    size_t ownSize = 0;
    nola::StrMap<SlowTagState> tags;
};

struct SlowStore
{
    std::mutex mu;
    std::unordered_map<const Bridge *, SlowBridge> map;
    static std::atomic<bool> &alive()
    {
        static std::atomic<bool> a{false};
        return a;
    }
    SlowStore()
    {
        alive().store(true, std::memory_order_release);
    }
    ~SlowStore()
    {
        alive().store(false, std::memory_order_release);
    }
};

SlowStore &slow_store()
{
    static SlowStore s;
    return s;
}

std::mutex &slow_mu()
{
    return slow_store().mu;
}

std::unordered_map<const Bridge *, SlowBridge> &slow_map()
{
    return slow_store().map;
}

SlowBridge &slow_bridge_locked(const Bridge &b)
{
    auto &sb = slow_map()[&b];
    const void *first = b.own.empty() ? nullptr : static_cast<const void *>(&b.own[0]);
    if (sb.sid != b.sid || sb.nonce != b.nonce || sb.ownFirst != first || sb.ownSize != b.own.size())
    {
        sb.tags.clear();
        sb.sid = b.sid;
        sb.nonce = b.nonce;
        sb.ownFirst = first;
        sb.ownSize = b.own.size();
    }
    return sb;
}

double slow_now()
{
    return sched().clock ? sched().clock() : now();
}

uint64_t cur_world_epoch()
{
    auto fn = world_epoch_fn();
    return fn ? fn() : 0;
}

std::string view_peer_key(const Bridge &b, int v)
{
    const uint64_t ep = cur_world_epoch();
    if (v < 0 || v >= kMaxClients)
        return std::to_string((unsigned long long)ep);
    const Peer &p = b.vw[(size_t)v].peer.p;
    return std::to_string((unsigned long long)ep) + "|" + p.id + "/" + std::to_string(p.sessions) + "/" +
           std::to_string((int)p.state) + "/" + (p.live ? "1" : "0");
}

std::string all_peer_key(const Bridge &b, int nv)
{
    std::string k = std::to_string((unsigned long long)cur_world_epoch());
    for (int v = 0; v < nv && v < kMaxClients; ++v)
    {
        const Peer &p = b.vw[(size_t)v].peer.p;
        k += ";" + p.id + "/" + std::to_string(p.sessions) + "/" + std::to_string((int)p.state) + "/" +
             (p.live ? "1" : "0");
    }
    return k;
}

bool slow_should_emit_locked(SlowBridge &sb, const std::string &tag, int v, const std::string &val, double t,
                             const std::string &pkey)
{
    auto &slot = sb.tags[tag].emit[(size_t)v];
    if (val.empty())
    {
        slot.lastSent.clear();
        slot.lastSentAt = -1e9;
        slot.nextKeyAt = -1e9;
        slot.pulseUntil = -1e9;
        return false;
    }
    const bool forced = (pkey != slot.forceKey);
    if (forced)
        slot.forceKey = pkey;
    const bool changed = (val != slot.lastSent);
    const bool rewind = (t < slot.lastSentAt);
    const bool keyDue = rewind || (t >= slot.nextKeyAt);
    if (forced || changed || keyDue)
    {
        slot.lastSent = val;
        slot.lastSentAt = t;
        slot.pulseUntil = t + kSlowPulse;
        slot.nextKeyAt = (forced || changed || rewind) ? (t + kSlowKeyGap + slow_key_phase(tag)) : (t + kSlowKeyGap);
        return true;
    }
    if (t <= slot.pulseUntil)
        return true;
    return false;
}

bool is_lane0_tag(std::string_view tag)
{
    static const nola::StrSet lane0 = [] {
        nola::StrSet s;
        std::vector<TsvRow> rows;
        bool hasLane = false;
        if (data_tsv("mc_tags.tsv", rows))
        {
            for (const auto &r : rows)
            {
                if (r.key.size() >= 2 && r.key[1] == "lane")
                {
                    hasLane = true;
                    if (r.v == "0" && !r.key[0].empty())
                        s.insert(r.key[0]);
                }
            }
        }
        if (!hasLane)
        {
            static const char *const kDef[] = {"H",  "CK", "CR", "@time", "@W",  "MV", "FH", "@shots", "MD", "D", "Dv",
                                               "ND", "FF", "L",  "RV",    "RVA", "GO", "WS", "TH",     "AN", "NA"};
            for (const char *t : kDef)
                s.insert(t);
        }
        return s;
    }();
    return lane0.count(tag) != 0;
}
} // namespace

Bridge::~Bridge()
{
    if (PeerAuxStore::life_state().load(std::memory_order_acquire) == 1)
    {
        auto &ps = peer_aux_store();
        std::lock_guard<std::mutex> lk(ps.mu);
        for (const auto &w : vw)
            ps.map.erase(&w.peer);
    }
    if (!SlowStore::alive().load(std::memory_order_acquire))
        return;
    std::lock_guard<std::mutex> lk(slow_mu());
    slow_map().erase(this);
}

size_t slow_map_size_for_test()
{
    if (!SlowStore::alive().load(std::memory_order_acquire))
        return 0;
    std::lock_guard<std::mutex> lk(slow_mu());
    return slow_map().size();
}

// Runs one producer or consumer with mu released. Callbacks re-enter the bridge (look_put, own_tag, on_tag), which
// takes mu, so the lock must not be held across them. The lock is re-taken before returning.
static bool guard_unlocked(std::unique_lock<std::mutex> &lk, const char *what, Mod m, int &errs, bool &off, Rearm &ra,
                           const std::function<void()> &fn)
{
    lk.unlock();
    const bool ok = sched().guard(what, m, errs, off, fn, &ra);
    lk.lock();
    return ok;
}

void Bridge::run_producers()
{
    X0_ASSERT_GAME_THREAD_AT("bridge.run_producers");
    std::unique_lock<std::mutex> g(mu);
    const size_t nOwn = own.size();
    const size_t nOwnV = ownv.size();
    top_prod_name.clear();
    top_prod_ms = 0;
    auto rec = [&](const std::string &tag, std::chrono::steady_clock::time_point t0) {
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms > top_prod_ms)
        {
            top_prod_ms = ms;
            top_prod_name = tag;
        }
    };
    bool hubv = hub_host();
    int nvh = hubv ? views_n() : 1;
    const double pnow = slow_now();
    std::string allKey;
    bool hasAllKey = false;
    auto getAllKey = [&]() -> const std::string & {
        if (!hasAllKey)
        {
            allKey = all_peer_key(*this, nvh);
            hasAllKey = true;
        }
        return allKey;
    };
    std::vector<uint8_t> skip(nOwn, 0);
    std::vector<double> ttls(nOwn, 0.0);
    bool anySlow = false;
    for (size_t idx = 0; idx < nOwn; ++idx)
    {
        ttls[idx] = slow_prod_ttl(own[idx].tag);
        if (ttls[idx] > 0.0)
            anySlow = true;
    }
    if (anySlow)
    {
        const std::string &pk = getAllKey();
        std::lock_guard<std::mutex> lk(slow_mu());
        auto &sb = slow_bridge_locked(*this);
        for (size_t idx = 0; idx < nOwn; ++idx)
        {
            if (ttls[idx] <= 0.0)
                continue;
            const auto &o = own[idx];
            if (!port(o.m))
            {
                sb.tags.erase(o.tag);
                continue;
            }
            const bool useHubP = hubv && (bool)o.pv;
            auto it = sb.tags.find(o.tag);
            if (it != sb.tags.end())
            {
                const auto &sc = it->second;
                const bool haveVal = useHubP ? o.vhas[0] : o.has;
                if (haveVal && sc.prodHubv == useHubP && sc.prodNvh == nvh && sc.prodPeerKey == pk &&
                    pnow >= sc.prodAt && (pnow - sc.prodAt) < ttls[idx])
                    skip[idx] = 1;
            }
        }
    }
    std::vector<size_t> ranSlow;
    for (size_t idx = 0; idx < nOwn; ++idx)
    {
        auto &o = own[idx];
        const bool slowCache = ttls[idx] > 0.0;
        if (!port(o.m))
        {
            o.has = false;
            o.vhas.fill(false);
            continue;
        }
        if (skip[idx])
            continue;
        const bool useHubP = hubv && (bool)o.pv;
        if (useHubP)
        {
            auto p0 = std::chrono::steady_clock::now();
            for (int v = 0; v < kMaxClients; ++v)
            {
                if (v >= nvh)
                {
                    o.vhas[(size_t)v] = false;
                    continue;
                }
                std::string r;
                if (guard_unlocked(g, ("own_tag_hub " + o.tag).c_str(), o.m, o.errs, o.off, o.rs, [&] { r = o.pv(v); }))
                {
                    if (!r.empty() && !o.tag.empty() && o.tag[0] != '@' && r[0] != '#')
                        r = "#" + o.tag + ":" + r;
                    o.vcache[(size_t)v] = r;
                    o.vhas[(size_t)v] = true;
                }
                else if (o.off)
                    o.vhas.fill(false);
            }
            rec(o.tag, p0);
            o.has = o.vhas[0];
            o.cache = o.vcache[0];
            if (slowCache)
                ranSlow.push_back(idx);
            continue;
        }
        o.vhas.fill(false);
        std::string r;
        auto p0 = std::chrono::steady_clock::now();
        if (guard_unlocked(g, ("own_tag " + o.tag).c_str(), o.m, o.errs, o.off, o.rs, [&] { r = o.p(); }))
        {
            if (!r.empty() && !o.tag.empty() && o.tag[0] != '@' && r[0] != '#')
                r = "#" + o.tag + ":" + r;
            o.cache = r;
            o.has = true;
        }
        else if (o.off)
            o.has = false;
        rec(o.tag, p0);
        if (slowCache)
            ranSlow.push_back(idx);
    }
    if (!ranSlow.empty())
    {
        const std::string &pk = getAllKey();
        std::lock_guard<std::mutex> lk(slow_mu());
        auto &sb = slow_bridge_locked(*this);
        for (size_t idx : ranSlow)
        {
            const auto &o = own[idx];
            auto &sc = sb.tags[o.tag];
            sc.prodAt = o.off ? -1e9 : pnow;
            sc.prodHubv = hubv && (bool)o.pv;
            sc.prodNvh = nvh;
            sc.prodPeerKey = pk;
        }
    }
    int nv = hub_host() ? views_n() : 1;
    for (size_t i = 0; i < nOwnV; ++i)
    {
        auto &o = ownv[i];
        if (!port(o.m))
        {
            o.has.fill(false);
            continue;
        }
        auto p0 = std::chrono::steady_clock::now();
        for (int v = 0; v < kMaxClients; ++v)
        {
            if (v >= nv)
            {
                o.has[(size_t)v] = false;
                continue;
            }
            std::string r;
            if (guard_unlocked(g, ("own_tag_view " + o.tag).c_str(), o.m, o.errs, o.off, o.rs, [&] { r = o.p(v); }))
            {
                if (!r.empty() && !o.tag.empty() && o.tag[0] != '@' && r[0] != '#')
                    r = "#" + o.tag + ":" + r;
                o.cache[(size_t)v] = r;
                o.has[(size_t)v] = true;
            }
            else if (o.off)
                o.has.fill(false);
        }
        rec(o.tag, p0);
    }
}

std::string Bridge::needs_out(double t)
{
    std::vector<std::string> v;
    for (auto it = need.begin(); it != need.end();)
    {
        if (t - it->second > 1 || rapps.count(it->first))
            it = need.erase(it);
        else
        {
            v.push_back(it->first);
            ++it;
        }
    }
    std::string o;
    for (size_t i = 0; i < v.size() && i < 16; ++i)
        o += (i ? "," : "") + v[i];
    return o;
}

std::string Bridge::apps_out(double t, int appsper)
{
    int n = 0;
    return apps_out(t, appsper, n);
}

std::string Bridge::apps_out(double t, int appsper, int &count)
{
    std::vector<std::string> out;
    auto is_ql = [](const LApp &a) { return a.js.find("\"mesh\":\"@x\"") != std::string::npos; };
    auto emit_pass = [&](bool want_ql) {
        for (auto it = lapps.begin(); it != lapps.end();)
        {
            LApp &a = it->second;
            if (t - a.used > 120)
            {
                it = lapps.erase(it);
                continue;
            }
            if (is_ql(a) == want_ql && t - a.used < 2)
            {
                bool burst = t - a.sent < 0.25;
                if (!burst && count < appsper && (a.sent < 0 || (rneed.count(a.h) && t - a.sent >= 1)))
                {
                    a.sent = t;
                    burst = true;
                }
                if (burst)
                {
                    out.push_back(a.js);
                    ++count;
                }
            }
            ++it;
        }
    };
    emit_pass(false); // Pass 1: non-QL equipment/burst entries
    emit_pass(true);  // Pass 2: QL @x chunks
    std::string o;
    for (size_t i = 0; i < out.size(); ++i)
        o += (i ? "," : "") + out[i];
    return o;
}

const Bridge::Own *Bridge::pseudo(std::string_view tag) const
{
    for (auto &o : own)
        if (o.tag == tag && o.has && port(o.m))
            return &o;
    return nullptr;
}

static void build_x1_idx(std::string_view x1, std::vector<Bridge::View::X1Span> &out)
{
    out.clear();
    size_t i = 0;
    while (i < x1.size())
    {
        if (x1[i] != '#')
        {
            ++i;
            continue;
        }
        size_t j = i + 1;
        if (j < x1.size() && up_az(x1[j]))
        {
            while (j < x1.size() && tag_ch(x1[j]))
                ++j;
            if (j < x1.size() && x1[j] == ':')
            {
                size_t pb = j + 1, pe = x1.find('#', pb);
                if (pe == std::string_view::npos)
                    pe = x1.size();
                out.push_back({(uint32_t)(i + 1), (uint32_t)(j - i - 1), (uint32_t)pb, (uint32_t)(pe - pb)});
                i = pe;
                continue;
            }
        }
        ++i;
    }
}

static bool is_std_tag(std::string_view tg)
{
    if (tg.empty() || !up_az(tg[0]))
        return false;
    for (size_t i = 1; i < tg.size(); ++i)
        if (!tag_ch(tg[i]))
            return false;
    return true;
}

static bool x1_idx_find(const std::string &x1, const std::vector<Bridge::View::X1Span> &spans, std::string_view tag,
                        std::string_view &val)
{
    const size_t xlen = x1.size();
    for (const auto &sp : spans)
    {
        if (sp.tl == tag.size() && (size_t)sp.tb + sp.tl <= xlen && (size_t)sp.pb + sp.pl <= xlen &&
            std::memcmp(x1.data() + sp.tb, tag.data(), sp.tl) == 0)
        {
            val = std::string_view(x1.data() + sp.pb, sp.pl);
            return true;
        }
    }
    return false;
}

const std::string &Bridge::make_x1(double t)
{
    return make_x1(t, bridge_cfg());
}

const std::string &Bridge::make_x1(double t, const Cfg &c)
{
    const bool is_hub = hub_host();
    const int nv = is_hub ? views_n() : 1;
    bool hubv = false;
    if (is_hub)
        for (auto &o : own)
            if (o.pv && port(o.m))
            {
                hubv = true;
                break;
            }
    const Own *lead = pseudo("@W");
    auto extract_nonce = [&](std::string_view base) {
        std::string hh;
        if (x1_first(base, "H", hh))
        {
            auto fl = split(hh, ',', true);
            if (fl.size() == 5)
                nonce = fl[4];
        }
    };
    auto personal_len = [&](int v) -> size_t {
        size_t sz = 0;
        if (v < 0 || v >= kMaxClients)
            return 0;
        for (const auto &p : ownv)
            if (p.has[(size_t)v] && port(p.m))
                sz += p.cache[(size_t)v].size();
        return sz;
    };
    auto append_personal = [&](int v, std::string &dst) {
        if (v < 0 || v >= kMaxClients)
            return;
        for (auto &p : ownv)
            if (p.has[(size_t)v] && port(p.m))
            {
                dst.append(p.cache[(size_t)v]);
                p.wireBytes += p.cache[(size_t)v].size();
            }
    };
    bool has_slow_omit = false;
    for (const auto &o : own)
        if (is_slow_omit_tag(o.tag) && port(o.m))
        {
            has_slow_omit = true;
            break;
        }
    const auto lanesProbe = g_lanesProbe.load(std::memory_order_acquire);
    bool needSlowEmit = has_slow_omit;
    if (needSlowEmit && lanesProbe)
    {
        needSlowEmit = false;
        for (int v = 0; v < nv && v < kMaxClients; ++v)
        {
            if (!lanesProbe(v))
            {
                needSlowEmit = true;
                break;
            }
        }
    }
    const bool per_view = hubv || (has_slow_omit && nv > 1);
    std::string pkeys[kMaxClients];
    if (needSlowEmit)
    {
        if (per_view)
        {
            for (int v = 0; v < nv && v < kMaxClients; ++v)
                pkeys[(size_t)v] = view_peer_key(*this, v);
        }
        else
            pkeys[0] = view_peer_key(*this, 0);
    }
    std::string nx;
    std::vector<std::string> view_xvs;
    if (per_view)
        view_xvs.resize((size_t)nv);
    {
        std::unique_lock<std::mutex> slowLk(slow_mu(), std::defer_lock);
        SlowBridge *sb = nullptr;
        if (needSlowEmit)
        {
            slowLk.lock();
            sb = &slow_bridge_locked(*this);
        }
        auto emit_tag = [&](const std::string &tag, int v, const std::string &val, const std::string &pkey) {
            if (!is_slow_omit_tag(tag) || v < 0 || v >= kMaxClients)
                return !val.empty();
            if (lanesProbe && lanesProbe(v))
                return !val.empty();
            return slow_should_emit_locked(*sb, tag, v, val, t, pkey);
        };
        if (!per_view)
        {
            size_t est = lead ? lead->cache.size() : 0;
            for (const auto &o : own)
            {
                if (o.tag.empty() || o.tag[0] == '@' || !o.has || !port(o.m))
                    continue;
                est += o.cache.size();
            }
            nx.reserve(est);
            if (lead)
                nx.append(lead->cache);
            for (auto &o : own)
            {
                if (o.tag.empty() || o.tag[0] == '@' || !o.has || !port(o.m))
                    continue;
                if (emit_tag(o.tag, 0, o.cache, pkeys[0]))
                {
                    nx.append(o.cache);
                    o.wireBytes += o.cache.size() * (uint64_t)nv;
                }
            }
            extract_nonce(nx);
        }
        else
        {
            for (int v = 0; v < nv; ++v)
            {
                std::string &xv = view_xvs[(size_t)v];
                const std::string &pkey = pkeys[(size_t)v];
                size_t est = (lead ? lead->cache.size() : 0) + personal_len(v);
                for (const auto &o : own)
                {
                    if (o.tag.empty() || o.tag[0] == '@' || !port(o.m))
                        continue;
                    if (hubv && o.pv)
                    {
                        if (o.vhas[(size_t)v])
                            est += o.vcache[(size_t)v].size();
                    }
                    else if (o.has)
                        est += o.cache.size();
                }
                xv.reserve(est);
                if (lead)
                    xv.append(lead->cache);
                for (auto &o : own)
                {
                    if (o.tag.empty() || o.tag[0] == '@' || !port(o.m))
                        continue;
                    if (hubv && o.pv)
                    {
                        if (o.vhas[(size_t)v] && emit_tag(o.tag, v, o.vcache[(size_t)v], pkey))
                        {
                            xv.append(o.vcache[(size_t)v]);
                            o.wireBytes += o.vcache[(size_t)v].size();
                        }
                    }
                    else if (o.has && emit_tag(o.tag, v, o.cache, pkey))
                    {
                        xv.append(o.cache);
                        o.wireBytes += o.cache.size();
                    }
                }
                if (v == 0)
                    extract_nonce(xv);
                append_personal(v, xv);
            }
        }
    }
    vx1.clear();
    if (nv > 1)
        vx1.reserve((size_t)(nv - 1));
    for (int v = 0; v < nv; ++v)
    {
        View &w = vw[(size_t)v];
        std::string xv;
        if (per_view)
            xv = std::move(view_xvs[(size_t)v]);
        else if (nv == 1)
        {
            size_t plen = personal_len(v);
            xv.swap(nx);
            if (plen)
                xv.reserve(xv.size() + plen);
            append_personal(v, xv);
        }
        else
        {
            xv.reserve(nx.size() + personal_len(v));
            xv.append(nx);
            append_personal(v, xv);
        }
        if (c.netrel)
        {
            w.nr.logs = &logs;
            bool ok = !(w.peer.p.state == Peer::silent || !w.peer.p.live);
            const std::string *pid = w.peer.p.id.empty() ? nullptr : &w.peer.p.id;
            xv = w.nr.out(xv, t, w.snap.x1raw, pid, ok, nonce, c.netrelmax, c.netrelper, c.netrelhold, c.netrelseen,
                          c.nrdoor);
        }
        if (v == 0)
            my_x1 = std::move(xv);
        else
            vx1.push_back(std::move(xv));
    }
    return my_x1;
}

std::string Bridge::make_body(const LocalIn &L, double t)
{
    return make_body(L, t, bridge_cfg());
}

std::string Bridge::make_body(const LocalIn &L, double t, const Cfg &c)
{
    std::lock_guard<std::mutex> g(mu);
    if (sid.empty())
    {
        uint64_t r = (uint64_t)wall_ms() * 6364136223846793005ULL + 1442695040888963407ULL;
        sid = std::to_string((long long)(wall_ms() / 1000)) + "-" +
              std::to_string((unsigned long long)((r >> 33) % 100000ULL + 1));
    }
    ++f;
    const std::string &x1 = make_x1(t, c);
    std::string_view tm = "\"gt\":-1.0,\"wt\":-1.0,\"wx\":-1";
    if (auto *o = pseudo("@time"))
        if (!o->cache.empty())
            tm = o->cache;
    std::string_view shots;
    if (auto *o = pseudo("@shots"))
        shots = o->cache;
    std::string nd = needs_out(t);
    if (auto *o = pseudo("@need"))
        if (!o->cache.empty())
            nd = nd.empty() ? o->cache : nd + "," + o->cache;
    int napps = 0;
    std::string ap = apps_out(t, c.appsper, napps);
    if (auto *o = pseudo("@apps"))
        if (!o->cache.empty())
            ap = ap.empty() ? o->cache : ap + "," + o->cache;
    std::string_view npcs = "[]";
    if (auto *o = pseudo("@npcs"))
        if (!o->cache.empty())
            npcs = o->cache;
    char b[512];
    const double pose_t = (c.iostamp && L.at > 0.0) ? L.at : t;
    int blen = std::snprintf(b, sizeof b,
                             "{\"v\":2,\"sid\":\"%s\",\"f\":%lld,\"t\":%.3f,\"x\":%.1f,\"y\":%.1f,\"z\":%.1f,\"vx\":%."
                             "1f,\"vy\":%.1f,\"yaw\":%.1f,\"pt\":%.1f,",
                             sid.c_str(), (long long)f, pose_t, L.x, L.y, L.z, L.vx, L.vy, L.yaw, L.pt);
    size_t head_len = blen > 0 ? std::min<size_t>((size_t)blen, sizeof(b) - 1) : 0;
    size_t vx_est = 0;
    if (!vx1.empty())
    {
        vx_est = 9;
        for (const auto &xv : vx1)
            vx_est += xv.size() + 3;
    }
    std::string body;
    body.reserve(head_len + tm.size() + x1.size() + shots.size() + nd.size() + ap.size() + npcs.size() + vx_est + 96);
    body.append(b, head_len);
    body.append(tm);
    body.append(",\"avmesh\":\"\",\"avparts\":\"\",\"x1\":\"");
    body.append(x1);
    body.append("\",\"shots\":\"");
    body.append(shots);
    body.append("\",\"need\":\"");
    body.append(nd);
    body.append("\",\"apps\":[");
    body.append(ap);
    body.append("],\"npcs\":");
    body.append(npcs);
    if (!vx1.empty())
    {
        body.append(",\"vx1\":[");
        for (size_t i = 0; i < vx1.size(); ++i)
        {
            if (i)
                body.push_back(',');
            body.push_back('"');
            body.append(vx1[i]);
            body.push_back('"');
        }
        body.push_back(']');
    }
    body.push_back('}');
    S2FR(fr::tx_snap(sid, f, body.size(), x1));
    S2FR(for (size_t i = 0; i < vx1.size(); ++i) fr::tx_view((int)i + 1, view_pid((int)i + 1), f, vx1[i]));
    return body;
}

bool Bridge::io_step(const LocalIn &L, double t)
{
    if (!L.ok)
    {
        ++nopawn;
        return false;
    }
    {
        std::lock_guard<std::mutex> g(mu);
        last_local = L;
    }
    roster_step(t);
    const Cfg cfg = bridge_cfg();
    if (mbox.bye)
    {
        std::string bsid;
        bool real = false;
        if (mbox.bye(bye_seen, bsid, real) && cfg.peerbye)
        {
            std::lock_guard<std::mutex> g(mu);
            bool was = peer.p.left;
            peer.on_bye(t, bsid, real);
            vw[0].pose_head = 0;
            vw[0].pose_len = 0;
            vw[0].has_last_pose = false;
            vw[0].snap_sid_hash = 0;
            if (!real)
                vw[0].snap.recv = -1;
            if (!was && peer.p.left)
                nola::diag::note("C1|bye|" + bsid, real ? "real" : "synthetic", t, [&] {
                    return "bridge.peer_bye view=0 origin=" + std::string(real ? "real" : "synthetic") +
                           " sid=" + lf_q(bsid);
                });
        }
    }
    std::string body = make_body(L, t, cfg);
    std::string npc_bin;
    {
        std::lock_guard<std::mutex> lk(g_npcBinMu);
        npc_bin.swap(g_pendingNpcBin);
    }
    const bool use_mb = mbox.on && mbox.on();
    std::string text;
    bool have0 = false;
    bool changed = false;
    if (use_mb)
    {
        if (drain_pose_ring(0))
            changed = true;
        if (!npc_bin.empty() && npc_bin.size() <= 0x7fffffffu)
        {
            const uint32_t blen = (uint32_t)npc_bin.size();
            const uint8_t hdr[11] = {0,
                                     'S',
                                     '2',
                                     'B',
                                     'I',
                                     'N',
                                     '1',
                                     (uint8_t)(blen & 0xffu),
                                     (uint8_t)((blen >> 8) & 0xffu),
                                     (uint8_t)((blen >> 16) & 0xffu),
                                     (uint8_t)((blen >> 24) & 0xffu)};
            body.reserve(body.size() + sizeof(hdr) + npc_bin.size());
            body.append(reinterpret_cast<const char *>(hdr), sizeof(hdr));
            body.append(npc_bin);
        }
        mbox.put(std::move(body));
        ++outs;
        std::string nx;
        if (mbox.get(nx))
        {
            mb_last = std::move(nx);
            if (mb_last.empty())
                ++noin;
            else
            {
                text = mb_last;
                have0 = true;
            }
        }
        else if (mb_last.empty())
            ++noin;
        else if (!touch_idle_view(0, t, cfg))
        {
            text = mb_last;
            have0 = true;
        }
    }
    else
    {
        if (!write_atomic(bridge_file(L"out.json"), body))
            ++outfail;
        else
            ++outs;
        if (!read_all(bridge_file(L"in.json"), text))
            ++noin;
        else
            have0 = true;
    }
    if (have0)
    {
        size_t z = text.find('\x1a');
        if (z != std::string::npos)
            text.resize(z);
        take_in_view(0, text, t, changed, cfg);
    }
    int nv = views_n();
    bool pbye = nv > 1 && cfg.peerbye;
    for (int v = 1; v < nv; ++v)
    {
        View &w = vw[(size_t)v];
        if (mbox.vbye && pbye)
        {
            std::string bsid;
            bool real = false;
            if (mbox.vbye(v, w.bye_seen, bsid, real))
            {
                std::lock_guard<std::mutex> g(mu);
                bool was = w.peer.p.left;
                w.peer.on_bye(t, bsid, real);
                w.pose_head = 0;
                w.pose_len = 0;
                w.has_last_pose = false;
                w.snap_sid_hash = 0;
                if (!real)
                    w.snap.recv = -1;
                if (!was && w.peer.p.left)
                    nola::diag::note("C1|vbye|" + std::to_string(v) + "|" + bsid, real ? "real" : "synthetic", t, [&] {
                        return "bridge.peer_bye view=" + std::to_string(v) + " pid=" + std::to_string(view_pid(v)) +
                               " origin=" + std::string(real ? "real" : "synthetic") + " sid=" + lf_q(bsid);
                    });
            }
        }
        std::string tv;
        if (use_mb)
        {
            if (drain_pose_ring(v))
                changed = true;
            std::string nx;
            if (mbox.vget && mbox.vget(v, nx))
            {
                w.mb_last = std::move(nx);
                if (w.mb_last.empty())
                    continue;
                tv = w.mb_last;
            }
            else if (w.mb_last.empty())
                continue;
            else if (touch_idle_view(v, t, cfg))
                continue;
            else
                tv = w.mb_last;
        }
        else if (!read_all(bridge_file(L"in_v" + std::to_wstring(v) + L".json"), tv))
            continue;
        size_t zv = tv.find('\x1a');
        if (zv != std::string::npos)
            tv.resize(zv);
        bool chv = false;
        take_in_view(v, tv, t, chv, cfg);
        changed = changed || chv;
    }
    return changed;
}

bool Bridge::drain_pose_ring(int v)
{
    if (!mbox.vpose || v < 0 || v >= kMaxClients)
        return false;
    PoseSample buf[View::kPoseCap];
    const size_t n = mbox.vpose(v, buf, View::kPoseCap);
    if (n == 0)
        return false;
    bool any = false;
    std::lock_guard<std::mutex> g(mu);
    View &w = vw[(size_t)v];
    for (size_t i = 0; i < n; ++i)
    {
        const PoseSample &ps = buf[i];
        if (!ps.has_pos)
            continue;
        if (w.pose_len == View::kPoseCap)
        {
            w.pose_q[w.pose_head] = ps;
            w.pose_head = (w.pose_head + 1) % View::kPoseCap;
        }
        else
        {
            w.pose_q[(w.pose_head + w.pose_len) % View::kPoseCap] = ps;
            ++w.pose_len;
        }
        w.last_pose_sid_hash = ps.sid_hash;
        w.last_pose_t = ps.t;
        w.last_pose_at = ps.at_s;
        w.has_last_pose = true;
        if (w.snap.ok && ps.sid_hash != 0 && ps.sid_hash == w.snap_sid_hash)
        {
            const bool dup = ps.t >= 0.0 && w.snap.t >= 0.0 && std::fabs(ps.t - w.snap.t) < 1e-6 && ps.x == w.snap.x &&
                             ps.y == w.snap.y && ps.z == w.snap.z;
            if (!dup)
            {
                w.snap.t = ps.t;
                w.snap.x = ps.x;
                w.snap.y = ps.y;
                w.snap.z = ps.z;
                w.snap.vx = ps.vx;
                w.snap.vy = ps.vy;
                w.snap.yaw = ps.yaw;
                w.snap.pt = ps.pt;
                w.snap.has_pos = true;
                w.snap.recv = ps.at_s;
                ++w.snap.seq;
                w.pending = true;
                any = true;
            }
        }
    }
    return any;
}

size_t Bridge::drain_view_poses(int v, PoseSample *out, size_t max_out)
{
    if (v < 0 || v >= kMaxClients || !out || max_out == 0)
        return 0;
    std::lock_guard<std::mutex> g(mu);
    View &w = vw[(size_t)v];
    const size_t n = std::min(w.pose_len, max_out);
    for (size_t i = 0; i < n; ++i)
    {
        out[i] = w.pose_q[w.pose_head];
        w.pose_head = (w.pose_head + 1) % View::kPoseCap;
    }
    w.pose_len -= n;
    return n;
}

// Frame-rate receive fast path. Only datagrams that are already queued are
// drained: the disk bridge file, the idle keep-alive touch, the byte counters
// and every transmit path stay on the 30 Hz io_step cadence.
bool Bridge::io_rx_drain_fast(double t)
{
    if (!mbox.on || !mbox.get || !mbox.on())
        return false;
    constexpr int kPerView = 4;
    const Cfg cfg = bridge_cfg();
    bool any = drain_pose_ring(0);
    std::string text;
    for (int i = 0; i < kPerView && mbox.get(text); ++i)
    {
        if (text.empty())
        {
            ++noin;
            continue;
        }
        mb_last = text;
        size_t z = mb_last.find('\x1a');
        if (z != std::string::npos)
            mb_last.resize(z);
        bool changed = false;
        take_in_view(0, mb_last, t, changed, cfg);
        any = true;
    }
    const int nv = views_n();
    if (nv > 1)
        for (int v = 1; v < nv; ++v)
        {
            if (drain_pose_ring(v))
                any = true;
            if (!mbox.vget)
                continue;
            View &w = vw[(size_t)v];
            std::string tv;
            for (int i = 0; i < kPerView && mbox.vget(v, tv); ++i)
            {
                if (tv.empty())
                    continue;
                w.mb_last = tv;
                size_t zv = w.mb_last.find('\x1a');
                if (zv != std::string::npos)
                    w.mb_last.resize(zv);
                bool chv = false;
                take_in_view(v, w.mb_last, t, chv, cfg);
                any = true;
            }
        }
    return any;
}

void Bridge::run_producers_p0()
{
    X0_ASSERT_GAME_THREAD_AT("bridge.run_producers_p0");
    std::unique_lock<std::mutex> g(mu);
    const size_t nOwn = own.size();
    const size_t nOwnV = ownv.size();
    const bool hubv = hub_host();
    const int nvh = hubv ? views_n() : 1;
    for (size_t idx = 0; idx < nOwn; ++idx)
    {
        auto &o = own[idx];
        if (!is_lane0_tag(o.tag))
            continue;
        if (!port(o.m))
        {
            o.has = false;
            o.vhas.fill(false);
            continue;
        }
        if (hubv && o.pv)
        {
            for (int v = 0; v < kMaxClients; ++v)
            {
                if (v >= nvh)
                {
                    o.vhas[(size_t)v] = false;
                    continue;
                }
                std::string r;
                if (guard_unlocked(g, ("own_tag_hub " + o.tag).c_str(), o.m, o.errs, o.off, o.rs, [&] { r = o.pv(v); }))
                {
                    if (!r.empty() && !o.tag.empty() && o.tag[0] != '@' && r[0] != '#')
                        r = "#" + o.tag + ":" + r;
                    o.vcache[(size_t)v] = r;
                    o.vhas[(size_t)v] = true;
                }
                else if (o.off)
                    o.vhas.fill(false);
            }
            o.has = o.vhas[0];
            o.cache = o.vcache[0];
            continue;
        }
        o.vhas.fill(false);
        std::string r;
        if (guard_unlocked(g, ("own_tag " + o.tag).c_str(), o.m, o.errs, o.off, o.rs, [&] { r = o.p(); }))
        {
            if (!r.empty() && !o.tag.empty() && o.tag[0] != '@' && r[0] != '#')
                r = "#" + o.tag + ":" + r;
            o.cache = r;
            o.has = true;
        }
        else if (o.off)
            o.has = false;
    }
    const int nv = hubv ? views_n() : 1;
    for (size_t i = 0; i < nOwnV; ++i)
    {
        auto &o = ownv[i];
        if (!is_lane0_tag(o.tag))
            continue;
        if (!port(o.m))
        {
            o.has.fill(false);
            continue;
        }
        for (int v = 0; v < kMaxClients; ++v)
        {
            if (v >= nv)
            {
                o.has[(size_t)v] = false;
                continue;
            }
            std::string r;
            if (guard_unlocked(g, ("own_tag_view " + o.tag).c_str(), o.m, o.errs, o.off, o.rs, [&] { r = o.p(v); }))
            {
                if (!r.empty() && !o.tag.empty() && o.tag[0] != '@' && r[0] != '#')
                    r = "#" + o.tag + ":" + r;
                o.cache[(size_t)v] = r;
                o.has[(size_t)v] = true;
            }
            else if (o.off)
                o.has.fill(false);
        }
    }
}

static std::string build_x1_p0_views(Bridge &b, std::vector<std::string> *vx1_out)
{
    const bool is_hub = b.hub_host();
    const int nv = is_hub ? b.views_n() : 1;
    const Bridge::Own *lead = is_lane0_tag("@W") ? b.pseudo("@W") : nullptr;
    if (vx1_out)
    {
        vx1_out->clear();
        if (nv > 1)
            vx1_out->reserve((size_t)(nv - 1));
    }
    std::string x0_out;
    for (int v = 0; v < nv; ++v)
    {
        std::string xv;
        if (lead)
            xv.append(lead->cache);
        for (auto &o : b.own)
        {
            if (o.tag.empty() || o.tag[0] == '@' || !port(o.m) || !is_lane0_tag(o.tag))
                continue;
            if (is_hub && o.pv)
            {
                if (o.vhas[(size_t)v])
                {
                    xv.append(o.vcache[(size_t)v]);
                    o.wireBytes += o.vcache[(size_t)v].size();
                }
            }
            else if (o.has)
            {
                xv.append(o.cache);
                o.wireBytes += o.cache.size();
            }
        }
        for (auto &p : b.ownv)
        {
            if (p.has[(size_t)v] && port(p.m) && is_lane0_tag(p.tag))
            {
                xv.append(p.cache[(size_t)v]);
                p.wireBytes += p.cache[(size_t)v].size();
            }
        }
        if (v == 0)
            x0_out = std::move(xv);
        else if (vx1_out)
            vx1_out->push_back(std::move(xv));
    }
    return x0_out;
}

std::string Bridge::make_x1_p0(double, const Cfg &)
{
    std::lock_guard<std::mutex> g(mu);
    return build_x1_p0_views(*this, nullptr);
}

std::string Bridge::make_body_p0(const LocalIn &L, double t, const Cfg &)
{
    std::lock_guard<std::mutex> g(mu);
    if (sid.empty())
    {
        uint64_t r = (uint64_t)wall_ms() * 6364136223846793005ULL + 1442695040888963407ULL;
        sid = std::to_string((long long)(wall_ms() / 1000)) + "-" +
              std::to_string((unsigned long long)((r >> 33) % 100000ULL + 1));
    }
    ++f;
    std::vector<std::string> p0_vx1;
    std::string x1 = build_x1_p0_views(*this, &p0_vx1);
    std::string_view tm = "\"gt\":-1.0,\"wt\":-1.0,\"wx\":-1";
    if (is_lane0_tag("@time"))
        if (auto *o = pseudo("@time"))
            if (!o->cache.empty())
                tm = o->cache;
    std::string_view shots;
    if (is_lane0_tag("@shots"))
        if (auto *o = pseudo("@shots"))
            shots = o->cache;
    char b[512];
    int blen = std::snprintf(b, sizeof b,
                             "{\"v\":2,\"p0_only\":1,\"sid\":\"%s\",\"f\":%lld,\"t\":%.3f,\"x\":%.1f,\"y\":%.1f,"
                             "\"z\":%.1f,\"vx\":%.1f,\"vy\":%.1f,\"yaw\":%.1f,\"pt\":%.1f,",
                             sid.c_str(), (long long)f, t, L.x, L.y, L.z, L.vx, L.vy, L.yaw, L.pt);
    size_t head_len = blen > 0 ? std::min<size_t>((size_t)blen, sizeof(b) - 1) : 0;
    size_t vx_est = 0;
    if (!p0_vx1.empty())
    {
        vx_est = 9;
        for (const auto &xv : p0_vx1)
            vx_est += xv.size() + 3;
    }
    std::string body;
    body.reserve(head_len + tm.size() + x1.size() + shots.size() + vx_est + 96);
    body.append(b, head_len);
    body.append(tm);
    body.append(",\"avmesh\":\"\",\"avparts\":\"\",\"x1\":\"");
    body.append(x1);
    body.append("\",\"shots\":\"");
    body.append(shots);
    body.append("\",\"need\":\"\",\"apps\":[],\"npcs\":[]");
    if (!p0_vx1.empty())
    {
        body.append(",\"vx1\":[");
        for (size_t i = 0; i < p0_vx1.size(); ++i)
        {
            if (i)
                body.push_back(',');
            body.push_back('"');
            body.append(p0_vx1[i]);
            body.push_back('"');
        }
        body.push_back(']');
    }
    body.push_back('}');
    return body;
}

bool Bridge::io_step_p0(double t)
{
    LocalIn L;
    {
        std::lock_guard<std::mutex> g(mu);
        if (!last_local.ok)
            return false;
        L = last_local;
    }
    run_producers_p0();
    std::string body = make_body_p0(L, t, bridge_cfg());
    if (mbox.on && mbox.on())
    {
        mbox.put(std::move(body));
        ++outs;
    }
    else
    {
        if (!write_atomic(bridge_file(L"out.json"), body))
            ++outfail;
        else
            ++outs;
    }
    return true;
}

std::string Bridge::take_in(const std::string &text, double t, bool &changed)
{
    return take_in_view(0, text, t, changed, bridge_cfg());
}

std::string Bridge::take_in_view(int v, const std::string &text, double t, bool &changed)
{
    return take_in_view(v, text, t, changed, bridge_cfg());
}

void Bridge::touch_idle_locked(View &w, double t, const Cfg &c)
{
    w.peer.update(w.snap, t, c.peersilent, c.peerleft, nonce);
    if (w.peer.p.state != Peer::silent)
        for (const auto &ak : w.app_keys)
        {
            auto it = rapps.find(ak);
            if (it != rapps.end())
                it->second.at = t;
        }
    for (auto it = rapps.begin(); it != rapps.end();)
        if (t - it->second.at > 120)
            it = rapps.erase(it);
        else
            ++it;
}

bool Bridge::touch_idle_view(int v, double t, const Cfg &c)
{
    std::lock_guard<std::mutex> g(mu);
    if (v < 0 || v >= kMaxClients)
        return false;
    View &w = vw[(size_t)v];
    if (!w.snap.ok)
        return false;
    touch_idle_locked(w, t, c);
    return true;
}

std::string Bridge::take_in_view(int v, const std::string &text, double t, bool &changed, const Cfg &c)
{
    std::lock_guard<std::mutex> g(mu);
    changed = false;
    if (v < 0 || v >= kMaxClients)
        return std::string();
    View &w = vw[(size_t)v];
    if (!text.empty() && w.snap.ok && text == w.last_in_text)
    {
        touch_idle_locked(w, t, c);
        changed = false;
        return w.has_merged ? w.merged_text : std::string();
    }
    Snap s;
    std::string_view apps_slice;
    size_t x1_vb = std::string::npos, x1_ve = std::string::npos;
    parse_snap(text, s, &apps_slice, &x1_vb, &x1_ve);
    if (!s.ok)
    {
        std::string rv = s.v >= 0 ? std::to_string(s.v) : std::string("nil");
        proto_err = "remote_v=" + rv + " local_v=2";
        if (t - proto_log_at >= 10)
        {
            proto_log_at = t;
            logs.push_back("net.proto_err view=" + std::to_string(v) + " remote_v=" + rv + " local_v=2 act=ignore");
        }
        w.last_in_text.clear();
        w.has_merged = false;
        S2FR(fr::rx_drop(v, view_pid(v), proto_err));
        return std::string();
    }
    proto_err.clear();
    ++reads;
    w.app_keys.clear();
    if (apps_slice.size() > 2)
    {
        for (auto &a : parse_apps_slice(apps_slice))
        {
            w.app_keys.push_back(a.a);
            rapps[a.a] = {a.parts, t};
        }
    }
    for (auto it = rapps.begin(); it != rapps.end();)
        if (t - it->second.at > 120)
            it = rapps.erase(it);
        else
            ++it;
    const uint64_t sid_h = s.sid.empty() ? 0 : nola::hash::xxh64(s.sid.data(), s.sid.size());
    if (w.snap.ok && sid_h != w.snap_sid_hash)
    {
        w.pose_head = 0;
        w.pose_len = 0;
        if (!w.has_last_pose || w.last_pose_sid_hash != sid_h)
            w.has_last_pose = false;
    }
    bool isnew = !w.snap.ok || (s.t >= 0 ? s.t != w.snap.t : (s.x != w.snap.x || s.y != w.snap.y || s.z != w.snap.z));
    if (!s.has_pos)
        isnew = false;
    const bool pose_match = w.has_last_pose && sid_h != 0 && sid_h == w.last_pose_sid_hash && s.t >= 0.0 &&
                            std::fabs(s.t - w.last_pose_t) < 1e-6;
    if (isnew)
    {
        s.seq = w.snap.seq + 1;
        s.recv = pose_match ? w.last_pose_at : t;
        changed = true;
        ++ins;
        S2FR(fr::rx_snap(v, view_pid(v), text, s.sid, s.x1raw));
    }
    else
    {
        s.seq = w.snap.seq;
        s.recv = pose_match ? w.last_pose_at : w.snap.recv;
    }
    w.snap_sid_hash = sid_h;
    w.rneed.clear();
    for (auto h : split_nonempty(s.need, ','))
        w.rneed.insert(std::string(h));
    int nv = views_n();
    if (nv == 1)
        rneed = w.rneed;
    else
    {
        rneed.clear();
        for (int i = 0; i < nv; ++i)
            rneed.insert(vw[(size_t)i].rneed.begin(), vw[(size_t)i].rneed.end());
    }
    w.peer.update(s, t, c.peersilent, c.peerleft, nonce);
    if (w.peer.p.sessions != w.sess_seen)
    {
        w.sess_seen = w.peer.p.sessions;
        w.new_sess = true;
    }
    std::string mx = s.x1raw;
    if (c.netrel && (v == 0 || hub_host()))
    {
        w.nr.logs = &logs;
        bool ok = !(w.peer.p.state == Peer::silent || !w.peer.p.live);
        const std::string *pid = w.peer.p.id.empty() ? nullptr : &w.peer.p.id;
        mx = w.nr.x1in(s.x1raw, t, pid, ok, nonce, c.netrelhold, c.netrelseen, c.nrdoor);
    }
    s.x1 = mx;
    const bool x1_changed = w.snap.ok && s.x1 != w.snap.x1;
    const bool rebuild_idx = !w.snap.ok || x1_changed;
    w.snap = std::move(s);
    if (rebuild_idx)
        build_x1_idx(w.snap.x1, w.x1_idx);
    if (changed || x1_changed)
        w.pending = true;
    w.last_in_text = text;
    if (mx == w.snap.x1raw)
    {
        w.has_merged = false;
        w.merged_text.clear();
        return std::string();
    }
    if (x1_vb == std::string::npos || x1_ve == std::string::npos || x1_ve > text.size() || x1_vb > x1_ve)
    {
        std::string cur;
        if (!json_str(text, "x1", cur, &x1_vb, &x1_ve))
        {
            w.has_merged = false;
            return std::string();
        }
    }
    w.merged_text.clear();
    w.merged_text.reserve(x1_vb + mx.size() + (text.size() - x1_ve));
    w.merged_text.append(text, 0, x1_vb);
    w.merged_text.append(mx);
    w.merged_text.append(text, x1_ve, text.size() - x1_ve);
    w.has_merged = true;
    return w.merged_text;
}

void Bridge::dispatch()
{
    int nv = views_n();
    for (int v = 0; v < nv; ++v)
        dispatch_view(v);
}

void Bridge::dispatch_view(int v)
{
    X0_ASSERT_GAME_THREAD_AT("bridge.dispatch_view");
    Snap s;
    std::vector<View::X1Span> spans;
    Peer pp;
    bool ns = false;
    {
        std::lock_guard<std::mutex> g(mu);
        View &w = vw[(size_t)v];
        ns = w.new_sess;
        w.new_sess = false;
        if (w.pending)
        {
            w.pending = false;
            s = w.snap;
            spans = w.x1_idx;
        }
        if (ns)
            pp = w.peer.p;
    }
    if (ns)
        for (size_t i = 0, n = cb_size(sesscbs); i < n; ++i)
        {
            auto &sc = cb_at(sesscbs, i);
            if (!port(sc.m))
                continue;
            sched().guard("on_view_session", sc.m, sc.errs, sc.off, [&] { sc.c(v, pp); }, &sc.rs);
        }
    if (!s.ok)
        return;
    if (v == 0)
    {
        if (is_client() && fi("hostcfg", 0) == 1 && !port(Mod::session) && !peer.p.loopback)
        {
            std::string_view hc;
            if (x1_idx_find(s.x1, spans, "HC", hc))
            {
                size_t sc = hc.find(';');
                std::string rest = sc == std::string_view::npos ? std::string() : std::string(hc.substr(sc + 1));
                static std::string sum;
                flags().hc_adopt(rest, hc_keys(), nullptr, peer.p.id, sum);
            }
        }
        else if (fi("hostcfg", 0) != 1 && !port(Mod::session) && !flags().ad.empty())
            flags().hc_give_back("hostcfg=0", "", nullptr);
        for (size_t i = 0, n = cb_size(cons); i < n; ++i)
        {
            auto &cn = cb_at(cons, i);
            if (!port(cn.m))
                continue;
            std::string_view val;
            bool has = false;
            if (pseudo_lead(cn.tag))
            {
                val = x1_lead(s.x1);
                has = !val.empty();
            }
            else
                has = x1_idx_find(s.x1, spans, cn.tag, val);
            if (!has)
                continue;
            auto c0 = std::chrono::steady_clock::now();
            sched().guard(("on_tag " + cn.tag).c_str(), cn.m, cn.errs, cn.off, [&] { cn.c(val, s); }, &cn.rs);
            double cms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            if (cms > top_con_ms)
            {
                top_con_ms = cms;
                top_con_name = std::string("tag/") + cn.tag;
            }
        }
        for (size_t i = 0, n = cb_size(snapcbs); i < n; ++i)
        {
            auto &sc = cb_at(snapcbs, i);
            if (!port(sc.m))
                continue;
            auto c0 = std::chrono::steady_clock::now();
            sched().guard("on_snap", sc.m, sc.errs, sc.off, [&] { sc.c(s); }, &sc.rs);
            double cms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            if (cms > top_con_ms)
            {
                top_con_ms = cms;
                top_con_name = std::string(mod_name(sc.m)) + "/snap";
            }
        }
    }
    for (size_t i = 0, n = cb_size(consv); i < n; ++i)
    {
        auto &cn = cb_at(consv, i);
        if (!port(cn.m))
            continue;
        std::string_view val;
        bool has = false;
        if (pseudo_lead(cn.tag))
        {
            val = x1_lead(s.x1);
            has = !val.empty();
        }
        else
            has = x1_idx_find(s.x1, spans, cn.tag, val);
        if (!has)
            continue;
        auto c0 = std::chrono::steady_clock::now();
        sched().guard(("on_tag_view " + cn.tag).c_str(), cn.m, cn.errs, cn.off, [&] { cn.c(val, s, v); }, &cn.rs);
        double cms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        if (cms > top_con_ms)
        {
            top_con_ms = cms;
            top_con_name = std::string("tagv/") + cn.tag;
        }
    }
}

int Bridge::rearm(const char *modFilter)
{
    std::lock_guard<std::mutex> g(mu);
    int n = 0;
    auto clear = [&](auto &cbs) {
        for (auto &e : cbs)
            if (rearm_match(e.m, modFilter) && rearm_clear(e.off, e.errs, e.rs))
                ++n;
    };
    clear(own);
    clear(ownv);
    clear(cons);
    clear(consv);
    clear(snapcbs);
    clear(sesscbs);
    return n;
}
} // namespace x0::in

namespace x0
{
const Snap &remote()
{
    return in::bridge().snap;
}
bool rpart(std::string_view tag, std::string &out)
{
    return rpart(tag, out, 0);
}
bool rpart(std::string_view tag, std::string &out, int view)
{
    auto &B = in::bridge();
    if (view < 0 || view >= B.views_n())
        return false;
    const auto &W = B.vw[(size_t)view];
    const Peer &P = W.peer.p;
    if (P.state == Peer::silent)
    {
        double k = fd("netlockkeep", 0);
        bool keep = k > 0 && (tag == "LK" || tag == "K") && now() - P.silent_at < k;
        if (!keep)
            return false;
    }
    if (!P.live)
        return false;
    if (B.pseudo_lead(tag))
    {
        out = std::string(in::x1_lead(W.snap.x1));
        return true;
    }
    if (in::is_std_tag(tag))
    {
        std::string_view val;
        if (!in::x1_idx_find(W.snap.x1, W.x1_idx, tag, val))
            return false;
        out.assign(val);
        return true;
    }
    return in::x1_first(W.snap.x1, tag, out);
}
const Peer &peer()
{
    return in::bridge().peer.p;
}
bool coop()
{
    auto &B = in::bridge();
    int nv = B.views_n();
    for (int v = 0; v < nv; ++v)
    {
        const Peer &p = B.vw[(size_t)v].peer.p;
        if (!p.loopback && (p.state == Peer::up || (p.state == Peer::silent && !p.left)))
            return true;
    }
    return false;
}
int views()
{
    return in::bridge().views_n();
}
bool peer_in_world(int view)
{
    return in::bridge().iw_in_world(view);
}
bool peer_loading(int view)
{
    return in::bridge().iw_loading(view);
}
int max_clients()
{
    auto &B = in::bridge();
    return B.ros.on ? std::clamp(B.ros.max, 1, kMaxClients) : 1;
}
bool hub()
{
    return in::bridge().hub_host();
}
const Roster &roster()
{
    return in::bridge().ros;
}
void coop_session_reset()
{
    X0_ASSERT_GAME_THREAD_AT("bridge.coop_session_reset");
    nola::diag::summary();
    nola::diag::reset();
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    double t = now();
    for (auto &w : B.vw)
    {
        w.peer.on_local_end(t);
        w.peer.has_first = false;
        w.peer.first_is_t = false;
        w.peer.first_t = 0;
        w.peer.p.live = false;
        w.peer.bye_has = false;
        w.peer.bye_sid.clear();
        w.bye_seen = 0;
        w.mb_last.clear();
        w.last_in_text.clear();
        w.merged_text.clear();
        w.has_merged = false;
        w.pending = false;
        w.rneed.clear();
        w.app_keys.clear();
        w.sess_seen = 0;
        w.new_sess = false;
        w.nr.sess(nullptr);
        w.x1_idx.clear();
        w.snap = Snap{};
        w.pose_head = 0;
        w.pose_len = 0;
        w.has_last_pose = false;
        w.snap_sid_hash = 0;
    }
    B.ros = Roster{};
    B.sid.clear();
    B.rneed.clear();
    B.need.clear();
    B.lapps.clear();
    B.rapps.clear();
    B.put_text.clear();
    B.put_h.clear();
    B.my_x1.clear();
    B.vx1.clear();
    B.proto_err.clear();
    if (in::SlowStore::alive().load(std::memory_order_acquire))
    {
        std::lock_guard<std::mutex> slk(in::slow_mu());
        in::slow_map().erase(&B);
    }
    if (in::PeerAuxStore::life_state().load(std::memory_order_acquire) == 1)
    {
        auto &ps = in::peer_aux_store();
        std::lock_guard<std::mutex> plk(ps.mu);
        for (const auto &w : B.vw)
            ps.map.erase(&w.peer);
    }
}
void coop_session_begin()
{
    rearm_all(nullptr);
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    for (auto &w : B.vw)
    {
        // coop_session_reset() ended the previous session with left=local=true; a new session must not inherit it.
        auto &p = w.peer.p;
        p.left = false;
        p.local = false;
        p.bye = false;
        p.state = Peer::none;
        p.silent_at = 0;
        w.peer.bye_has = false;
        w.peer.bye_sid.clear();
    }
}
const Snap &remote(int view)
{
    static const Snap none{};
    auto &B = in::bridge();
    return view >= 0 && view < B.views_n() ? B.vw[(size_t)view].snap : none;
}
const Peer &peer(int view)
{
    static const Peer none{};
    auto &B = in::bridge();
    return view >= 0 && view < B.views_n() ? B.vw[(size_t)view].peer.p : none;
}
int view_pid(int view)
{
    auto &B = in::bridge();
    return view >= 0 && view < B.views_n() ? B.view_pid(view) : -1;
}
int view_of_pid(int pid)
{
    auto &B = in::bridge();
    for (int v = 0; v < B.views_n(); ++v)
        if (B.view_pid(v) == pid)
            return v;
    return -1;
}
int my_pid()
{
    if (is_host())
        return 0;
    auto &B = in::bridge();
    return B.ros.on && B.ros.you > 0 ? B.ros.you : 1;
}
void each_view(const std::function<void(int view, const Snap &s, const Peer &p)> &fn)
{
    auto &B = in::bridge();
    int nv = B.views_n();
    for (int v = 0; v < nv; ++v)
        fn(v, B.vw[(size_t)v].snap, B.vw[(size_t)v].peer.p);
}
bool own_tag_view(Mod m, std::string_view tag, ProducerV p)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    auto taken = [&](Mod by) {
        log(LogLevel::Warn, "bridge.tag_refused tag=" + std::string(tag) + " mod=" + mod_name(m) +
                                " owner=" + mod_name(by) + " why=already_owned");
        return false;
    };
    for (auto &o : B.own)
        if (o.tag == tag)
            return taken(o.m);
    for (auto &o : B.ownv)
        if (o.tag == tag)
            return taken(o.m);
    in::Bridge::OwnV o{m, std::string(tag), std::move(p)};
    B.ownv.push_back(std::move(o));
    return true;
}
bool own_tag_hub(Mod m, std::string_view tag, ProducerV p)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    for (auto &o : B.own)
        if (o.tag == tag)
        {
            if (o.m != m || o.pv)
            {
                log(LogLevel::Warn,
                    "bridge.tag_refused tag=" + std::string(tag) + " mod=" + mod_name(m) + " why=hub_conflict");
                return false;
            }
            o.pv = std::move(p);
            return true;
        }
    log(LogLevel::Warn, "bridge.tag_refused tag=" + std::string(tag) + " mod=" + mod_name(m) + " why=no_own_tag");
    return false;
}
void on_tag_view(Mod m, std::string_view tag, ConsumerV c)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    B.consv.push_back({m, std::string(tag), std::move(c)});
}
void on_view_session(Mod m, std::function<void(int view, const Peer &p)> c)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    B.sesscbs.push_back({m, std::move(c)});
}
const std::string &my_nonce()
{
    return in::bridge().nonce;
}
bool in_world(double x, double y, double z)
{
    if (fi("kzsafe", 0) != 1)
        return true;
    if (x != x || y != y || z != z)
        return false;
    double xy = fd("kzxy", 5000000);
    if (std::fabs(x) > xy || std::fabs(y) > xy)
        return false;
    return z >= fd("killz", -20000) && z <= fd("kztop", 1000000);
}
int x1_budget()
{
    auto &B = in::bridge();
    if (!B.mbox.budget)
        return 0;
    int nv = B.hub_host() ? B.views_n() : 1;
    int best = 0;
    for (int v = 0; v < nv; ++v)
    {
        int b = B.mbox.budget(v);
        if (b > 0 && (best == 0 || b < best))
            best = b;
    }
    return best;
}

bool own_tag(Mod m, std::string_view tag, Producer p)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    for (auto &o : B.own)
        if (o.tag == tag)
        {
            log(LogLevel::Warn, "bridge.tag_refused tag=" + std::string(tag) + " mod=" + mod_name(m) +
                                    " owner=" + mod_name(o.m) + " why=already_owned");
            return false;
        }
    for (auto &o : B.ownv)
        if (o.tag == tag)
        {
            log(LogLevel::Warn, "bridge.tag_refused tag=" + std::string(tag) + " mod=" + mod_name(m) +
                                    " owner=" + mod_name(o.m) + " why=already_owned");
            return false;
        }
    B.own.push_back({m, std::string(tag), std::move(p), std::string(), false});
    return true;
}
void on_tag(Mod m, std::string_view tag, Consumer c)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    B.cons.push_back({m, std::string(tag), std::move(c)});
}
void on_snap(Mod m, std::function<void(const Snap &s)> c)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    B.snapcbs.push_back({m, std::move(c)});
}
std::string look_put(const std::string &text)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    double t = now();
    if (B.put_text != text || B.put_h.empty())
    {
        B.put_text = text;
        B.put_h = in::hash_hex(std::string("@x\x01") + text);
    }
    auto &a = B.lapps[B.put_h];
    if (a.h.empty())
    {
        a.h = B.put_h;
        a.text = text;
        a.js = "{\"a\":\"" + a.h + "\",\"mesh\":\"@x\",\"parts\":\"" + text + "\",\"mats\":\"\",\"statics\":\"\"}";
    }
    a.used = t;
    return B.put_h;
}
bool look_get(const std::string &hash, std::string &text)
{
    auto &B = in::bridge();
    std::lock_guard<std::mutex> g(B.mu);
    auto it = B.rapps.find(hash);
    if (it != B.rapps.end())
    {
        it->second.at = now();
        text = it->second.parts;
        return true;
    }
    B.need[hash] = now();
    return false;
}
} // namespace x0

namespace x0::in
{
namespace
{
std::string jstr(std::string_view s)
{
    std::string o;
    o.reserve(s.size() + 8);
    o.push_back('"');
    for (unsigned char ch : s)
    {
        if (ch == '"')
            o += "\\\"";
        else if (ch == '\\')
            o += "\\\\";
        else if (ch == '\b')
            o += "\\b";
        else if (ch == '\f')
            o += "\\f";
        else if (ch == '\n')
            o += "\\n";
        else if (ch == '\r')
            o += "\\r";
        else if (ch == '\t')
            o += "\\t";
        else if (ch < 32 || ch == 127)
        {
            char u[8];
            std::snprintf(u, sizeof u, "\\u%04x", (unsigned)ch);
            o += u;
        }
        else
            o.push_back((char)ch);
    }
    o.push_back('"');
    return o;
}
bool head_num(const std::string &h, const char *k, double &v)
{
    std::string key = std::string("\"") + k + "\":";
    size_t p = h.find(key);
    if (p == std::string::npos)
        return false;
    const char *s = h.c_str() + p + key.size();
    char *e = nullptr;
    v = std::strtod(s, &e);
    return e != s;
}
std::string fv(std::string_view k)
{
    return flag(k).str();
}
} // namespace

std::string state_json(bool in_world, const double *hp, const double *mx, const bool *alive, const std::string *level,
                       const bool *paused)
{
    auto &B = bridge();
    std::string tm, perr;
    {
        std::lock_guard<std::mutex> g(B.mu);
        if (auto *o = B.pseudo("@time"))
            tm = o->cache;
        perr = B.proto_err;
    }
    double gt = -1, wt = -1, wx = -1;
    head_num(tm, "gt", gt);
    head_num(tm, "wt", wt);
    head_num(tm, "wx", wx);
    char b[64];
    auto f1 = [&](const double *v) -> std::string {
        if (!v)
            return "null";
        std::snprintf(b, sizeof b, "%.1f", *v);
        return b;
    };
    auto f0 = [&](double v) -> std::string {
        if (v < 0)
            return "null";
        std::snprintf(b, sizeof b, "%.0f", v);
        return b;
    };
    std::string o = "{\"t\":" + std::to_string((long long)(wall_ms() / 1000));
    o += ",\"role\":" + jstr(role());
    o += std::string(",\"in_world\":") + (in_world ? "true" : "false");
    o += std::string(",\"dead\":") + (alive ? (*alive ? "false" : "true") : "null");
    o += ",\"health\":" + f1(hp) + ",\"max_health\":" + f1(mx);
    o += ",\"level\":" + (level ? jstr(*level) : std::string("null"));
    o += std::string(",\"paused\":") + (paused ? (*paused ? "true" : "false") : "null");
    o += ",\"mod_ver\":" + jstr("v37-b53-cpp");
    o += ",\"autowalk\":" + fv("autowalk") + ",\"god\":" + fv("playergod") + ",\"god_methods\":" + jstr("-") +
         ",\"god_layers\":" + jstr(fv("godlayers"));
    o += ",\"pawns\":null,\"npcs_scan\":null,\"mirrors\":null,\"mirror_errs\":null";
    o += ",\"game_tod\":" + f0(gt) + ",\"weather_tod\":" + f0(wt) +
         ",\"weather\":" + (wx < 0 ? std::string("null") : std::to_string((long long)wx));
    o += ",\"godtest\":null,\"proto_err\":" + (perr.empty() ? std::string("null") : jstr(perr)) + "}";
    return o;
}
} // namespace x0::in

extern "C" void s2x_bridge_set_net_probe(bool (*fn)(int view, double *last_rx_age, bool *sx_busy))
{
    x0::in::g_netProbe.store(fn, std::memory_order_release);
}
extern "C" void s2x_bridge_set_lanes_probe(bool (*fn)(int view))
{
    x0::in::g_lanesProbe.store(fn, std::memory_order_release);
}
extern "C" void s2x_bridge_set_iw_probe(bool (*fn)(int view, bool *loading))
{
    x0::in::g_iwProbe.store(fn, std::memory_order_release);
}
