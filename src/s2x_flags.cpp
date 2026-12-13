#include "s2x_int.h"
#include "nola_diag.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace x0::in
{
std::recursive_mutex g_flags_mu;
static bool is_lua_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}
static bool is_w(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
using nola::lf_q;

bool lua_tonumber(std::string_view s0, Val &out)
{
    size_t b = 0, e = s0.size();
    while (b < e && is_lua_space(s0[b]))
        ++b;
    while (e > b && is_lua_space(s0[e - 1]))
        --e;
    std::string s(s0.substr(b, e - b));
    if (s.empty())
        return false;
    for (char c : s)
        if (c == 'n' || c == 'N')
            return false;
    size_t i = 0;
    bool neg = false;
    if (s[i] == '-' || s[i] == '+')
    {
        neg = s[i] == '-';
        ++i;
    }
    if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X'))
    {
        size_t j = i + 2;
        bool any = false, isint = true;
        uint64_t a = 0;
        for (; j < s.size(); ++j)
        {
            char c = s[j];
            int d = (c >= '0' && c <= '9')   ? c - '0'
                    : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                    : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                             : -1;
            if (d < 0)
            {
                isint = false;
                break;
            }
            a = a * 16 + (uint64_t)d;
            any = true;
        }
        if (isint && any)
        {
            out = Val::I((int64_t)(neg ? (0 - a) : a));
            return true;
        }
        char *endp = nullptr;
        errno = 0;
        double d = std::strtod(s.c_str(), &endp);
        if (endp && *endp == 0)
        {
            out = Val::F(d);
            return true;
        }
        return false;
    }
    bool digits = i < s.size();
    for (size_t j = i; j < s.size(); ++j)
        if (s[j] < '0' || s[j] > '9')
        {
            digits = false;
            break;
        }
    if (digits)
    {
        uint64_t a = 0;
        bool ovf = false;
        for (size_t j = i; j < s.size(); ++j)
        {
            uint64_t d = (uint64_t)(s[j] - '0');
            if (a > (UINT64_MAX - d) / 10)
            {
                ovf = true;
                break;
            }
            a = a * 10 + d;
        }
        if (!ovf && (a <= (uint64_t)INT64_MAX || (neg && a == (uint64_t)INT64_MAX + 1)))
        {
            out = Val::I(neg ? (int64_t)(0 - a) : (int64_t)a);
            return true;
        }
    }
    for (char c : s)
        if (!((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-'))
            return false;
    char *endp = nullptr;
    double d = std::strtod(s.c_str(), &endp);
    if (!endp || *endp != 0 || endp == s.c_str())
        return false;
    out = Val::F(d);
    return true;
}

std::string lua_num_str(double v)
{
    if (std::isinf(v))
        return v > 0 ? "inf" : "-inf";
    if (std::isnan(v))
        return v != v && std::signbit(v) ? "-nan" : "nan";
    char b[64];
    std::snprintf(b, sizeof b, "%.14g", v);
    bool looks_int = true;
    for (char *p = b; *p; ++p)
        if (!((*p >= '0' && *p <= '9') || *p == '-'))
        {
            looks_int = false;
            break;
        }
    std::string r(b);
    if (looks_int)
        r += ".0";
    return r;
}
} // namespace x0::in

namespace x0
{
double Val::num() const
{
    if (k == i)
        return (double)iv;
    if (k == f)
        return fv;
    if (k == s)
    {
        Val t;
        if (in::lua_tonumber(sv, t))
            return t.num();
    }
    return 0;
}
int64_t Val::integer() const
{
    if (k == i)
        return iv;
    if (k == f)
        return (int64_t)fv;
    if (k == s)
    {
        Val t;
        if (in::lua_tonumber(sv, t))
            return t.integer();
    }
    return 0;
}
std::string Val::str() const
{
    if (k == i)
        return std::to_string(iv);
    if (k == f)
        return in::lua_num_str(fv);
    if (k == s)
        return sv;
    return "nil";
}
bool Val::operator==(const Val &o) const
{
    if (k == nil || o.k == nil)
        return k == o.k;
    if (k == s || o.k == s)
        return k == o.k && sv == o.sv;
    if (k == i && o.k == i)
        return iv == o.iv;
    return num() == o.num();
}
Val Val::I(int64_t v)
{
    Val r;
    r.k = i;
    r.iv = v;
    return r;
}
Val Val::F(double v)
{
    Val r;
    r.k = f;
    r.fv = v;
    return r;
}
Val Val::S(std::string v)
{
    Val r;
    r.k = s;
    r.sv = std::move(v);
    return r;
}
} // namespace x0

namespace x0::in
{
static FlagNotify g_notify;
static HcAdoptHook g_hc_hook;
static bool g_tablesLoaded = false;
static double g_tablesRetryAt = 0;
void flags_set_notify(FlagNotify n)
{
    std::lock_guard<std::recursive_mutex> lk(g_flags_mu);
    g_notify = std::move(n);
}
void flags_set_hc_hook(HcAdoptHook h)
{
    std::lock_guard<std::recursive_mutex> g(g_flags_mu);
    g_hc_hook = std::move(h);
}
struct FlagNote
{
    std::string k;
    Val before, after;
};
static void fire_notes(const std::vector<FlagNote> &notes)
{
    if (notes.empty())
        return;
    FlagNotify cb;
    {
        std::lock_guard<std::recursive_mutex> lk(g_flags_mu);
        cb = g_notify;
    }
    if (!cb)
        return;
    for (const auto &n : notes)
        cb(n.k, n.before, n.after);
}

bool dev_locked(std::string_view)
{
    return false;
}

static std::atomic<uint32_t> g_flagMapEpoch{1};
static std::atomic<uint64_t> g_flagDynCalls{0};
// Keep replaced flag maps alive under g_flags_mu so transient FlagEnt* pointers
// observed by lock-free Flag readers before an epoch bump remain valid.
static std::deque<nola::StrMap<FlagEnt>> g_retiredFlagMaps;

Flags &flags()
{
    static Flags f;
    return f;
}

Flags &Flags::operator=(const Flags &o)
{
    if (this != &o)
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        if (this == &flags())
        {
            g_flagMapEpoch.fetch_add(1, std::memory_order_acq_rel);
            if (!m.empty())
                g_retiredFlagMaps.push_back(std::move(m));
        }
        m = o.m;
        own = o.own;
        ad = o.ad;
        last_dup_sig = o.last_dup_sig;
        dup_defaults = o.dup_defaults;
    }
    return *this;
}

Flags &Flags::operator=(Flags &&o) noexcept
{
    if (this != &o)
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        if (this == &flags())
        {
            g_flagMapEpoch.fetch_add(1, std::memory_order_acq_rel);
            if (!m.empty())
                g_retiredFlagMaps.push_back(std::move(m));
        }
        m = std::move(o.m);
        own = std::move(o.own);
        ad = std::move(o.ad);
        last_dup_sig = std::move(o.last_dup_sig);
        dup_defaults = std::move(o.dup_defaults);
    }
    return *this;
}

FlagEnt &Flags::ent(std::string_view k)
{
    std::lock_guard<std::recursive_mutex> g(g_flags_mu);
    auto it = m.find(k);
    if (it != m.end())
        return it->second;
    return m.try_emplace(std::string(k)).first->second;
}
const Val *Flags::find(std::string_view k) const
{
    std::lock_guard<std::recursive_mutex> g(g_flags_mu);
    auto it = m.find(k);
    return it == m.end() ? nullptr : &it->second.v;
}
void Flags::set_default(std::string_view k, const Val &v, bool lua_known)
{
    std::lock_guard<std::recursive_mutex> g(g_flags_mu);
    FlagEnt &e = ent(k);
    e.def = v;
    e.v = v;
    e.sync_atomics();
    e.has_def = true;
    e.lua_known = e.lua_known || lua_known;
}

std::vector<FlagLine> parse_flags_text(std::string_view text)
{
    std::vector<FlagLine> out;
    size_t pos = 0;
    int ln = 0;
    while (pos <= text.size())
    {
        size_t nl = text.find('\n', pos);
        bool last = nl == std::string_view::npos;
        std::string_view line = text.substr(pos, last ? std::string_view::npos : nl - pos);
        if (last && line.empty())
            break;
        ++ln;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
            (unsigned char)line[2] == 0xBF)
            line.remove_prefix(3);
        size_t i = 0;
        while (i < line.size() && is_lua_space(line[i]))
            ++i;
        size_t kb = i;
        while (i < line.size() && (is_w(line[i]) || line[i] == '_'))
            ++i;
        size_t ke = i;
        if (ke > kb)
        {
            while (i < line.size() && is_lua_space(line[i]))
                ++i;
            if (i < line.size() && line[i] == '=')
            {
                ++i;
                while (i < line.size() && is_lua_space(line[i]))
                    ++i;
                size_t vb = i;
                while (i < line.size() && (is_w(line[i]) || line[i] == '.' || line[i] == '-' || line[i] == '_' ||
                                           line[i] == ',' || line[i] == ':'))
                    ++i;
                if (i > vb)
                    out.push_back({std::string(line.substr(kb, ke - kb)), std::string(line.substr(vb, i - vb)), ln});
            }
        }
        if (last)
            break;
        pos = nl + 1;
    }
    return out;
}

static Val coerce(const Val &cur, const Val &def, bool has_def, const std::string &raw)
{
    if (cur.k == Val::s)
        return Val::S(raw);
    Val n;
    if (cur.k != Val::nil)
    {
        if (lua_tonumber(raw, n))
            return n;
        return cur;
    }
    if (has_def && def.k == Val::s)
        return Val::S(raw);
    if (lua_tonumber(raw, n))
        return n;
    return Val::S(raw);
}

static bool is_deprecated_flag(std::string_view k)
{
    return k == "net" || k == "hostcoopsave" || k == "pupanimfix" || k == "qbkeypulse" || k == "qcondre";
}

static std::set<std::string> g_unk_seen;
static size_t flag_edit_distance(std::string_view a, std::string_view b)
{
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j)
        prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i)
    {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0u : 1u)});
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

static std::string redact_val(bool priv, std::string_view raw)
{
    if (!priv || raw.empty())
        return std::string(raw);
    return "<redacted>";
}

static bool is_priv_locked(const Flags &f, std::string_view k)
{
    auto it = f.m.find(k);
    return it != f.m.end() && it->second.priv;
}

// A client that edits a host-controlled (hc) option only changes its own stored value: the host's
// value replaces it while connected. Tell the player, once per change, instead of staying silent.
static void hc_local_warn(std::vector<std::string> *logs, std::string_view key, const FlagEnt &en, const Val &nv,
                          std::string_view why, bool adopted)
{
    if (!logs || !en.hc || !is_client())
        return;
    logs->push_back("flags.hc_local key=" + std::string(key) + " val=" + lf_q(redact_val(en.priv, nv.str())) +
                    " why=" + lf_q(why) + " adopted=" + (adopted ? "1" : "0") + " note=" +
                    lf_q(adopted ? "host value stays in effect until the host drops it"
                                 : "host value replaces this one while connected"));
}

int Flags::apply_text(std::string_view text, std::vector<std::string> *logs, bool all)
{
    int changed = 0;
    std::vector<FlagNote> notes;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        static std::set<std::string> g_dep_seen;
        auto lines = parse_flags_text(text);
        std::map<std::string, std::vector<std::pair<int, std::string>>> seen;
        std::vector<std::string> order;
        for (auto &l : lines)
        {
            if (is_deprecated_flag(l.k))
                continue;
            auto &v = seen[l.k];
            if (v.empty())
                order.push_back(l.k);
            v.push_back({l.line, l.v});
        }
        std::string sig;
        std::vector<std::string> duplog;
        for (auto &k : order)
        {
            auto &v = seen[k];
            if (v.size() < 2)
                continue;
            const bool priv = is_priv_locked(*this, k);
            std::string lines_v;
            for (size_t j = 0; j < v.size(); ++j)
                lines_v += (j ? "," : "") + std::to_string(v[j].first) + ":" + redact_val(priv, v[j].second);
            std::string t = "key=" + k + " lines=" + lf_q(lines_v) + " win=" + lf_q(redact_val(priv, v.back().second));
            sig += t + ";";
            duplog.push_back(t);
        }
        if (sig != last_dup_sig)
        {
            last_dup_sig = sig;
            if (logs)
                for (auto &d : duplog)
                    logs->push_back("flags.dup " + d);
        }
        std::map<std::string, Val> first;
        for (auto &l : lines)
        {
            if (is_deprecated_flag(l.k))
            {
                if (g_dep_seen.insert(l.k).second && logs)
                    logs->push_back("flags.deprecated key=" + l.k + " action=ignored");
                continue;
            }
            auto it = m.find(l.k);
            if (logs && g_tablesLoaded && !is_deprecated_flag(l.k) && !dev_locked(l.k) &&
                (it == m.end() || !it->second.has_def) && g_unk_seen.insert(l.k).second)
            {
                std::string best = "-";
                size_t bestD = 3;
                for (const auto &[k, e] : m)
                {
                    if (!e.has_def)
                        continue;
                    size_t d = flag_edit_distance(l.k, k);
                    if (d <= 2 && (d < bestD || (d == bestD && k < best)))
                    {
                        bestD = d;
                        best = k;
                    }
                }
                logs->push_back("flags.unknown key=" + lf_q(l.k) + " near=" + lf_q(best));
            }
            if (it == m.end() || !it->second.has_def || dev_locked(l.k))
                continue;
            FlagEnt &en = it->second;
            bool adopted = ad.count(l.k) != 0;
            bool ext_adopted = false;
            Val ext_own;
            if (!adopted && g_hc_hook.get_own && g_hc_hook.get_own(l.k, ext_own))
                ext_adopted = true;
            auto oi = own.find(l.k);
            Val cur = adopted && oi != own.end() ? oi->second : (ext_adopted ? ext_own : en.v);
            Val nv = coerce(cur, en.def, en.has_def, l.v);
            if (nv == cur)
                continue;
            if (logs && (all || !en.lua_known))
                logs->push_back("flags.change key=" + l.k + " from=" + lf_q(redact_val(en.priv, cur.str())) +
                                " to=" + lf_q(redact_val(en.priv, nv.str())) + " src=file");
            hc_local_warn(logs, l.k, en, nv, "file", adopted || ext_adopted);
            if (adopted)
            {
                own[l.k] = nv;
                continue;
            }
            if (ext_adopted)
            {
                if (g_hc_hook.set_own)
                    g_hc_hook.set_own(l.k, nv);
                continue;
            }
            if (!first.count(l.k))
                first[l.k] = en.v;
            en.v = nv;
            en.sync_atomics();
        }
        for (auto &[k, before] : first)
        {
            FlagEnt &en = m[k];
            if (en.v == before)
                continue;
            ++changed;
            notes.push_back({k, before, en.v});
        }
    }
    fire_notes(notes);
    return changed;
}

bool Flags::set(std::string_view k, const Val &v, std::vector<std::string> *logs, std::string_view why)
{
    FlagNote note;
    FlagNotify cb;
    bool changed = false;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        FlagEnt &e = ent(k);
        if (dev_locked(k) || (e.v == v && e.v.k == v.k))
            return false;
        Val before = e.v;
        e.v = v;
        e.sync_atomics();
        if (logs)
            logs->push_back("flags.change key=" + std::string(k) + " from=" + lf_q(redact_val(e.priv, before.str())) +
                            " to=" + lf_q(redact_val(e.priv, v.str())) + " why=" + lf_q(why));
        if (why == "console")
            hc_local_warn(logs, k, e, v, why, ad.count(std::string(k)) != 0);
        note = {std::string(k), std::move(before), v};
        cb = g_notify;
        changed = true;
    }
    if (changed && cb)
        cb(note.k, note.before, note.after);
    return changed;
}

bool Flags::reset_to_default(std::string_view k, std::vector<std::string> *logs, std::string_view why)
{
    FlagNote note;
    FlagNotify cb;
    bool changed = false;
    bool notify = false;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        if (dev_locked(k))
            return false;
        auto it = m.find(k);
        if (it == m.end() || !it->second.has_def)
            return false;
        FlagEnt &en = it->second;
        const std::string ks(k);
        const bool adopted = ad.count(ks) != 0;
        bool ext_adopted = false;
        Val ext_own;
        if (!adopted && g_hc_hook.get_own && g_hc_hook.get_own(ks, ext_own))
            ext_adopted = true;
        if (adopted)
        {
            auto oi = own.find(ks);
            Val cur = oi != own.end() ? oi->second : en.v;
            if (cur == en.def && cur.k == en.def.k)
                return false;
            own[ks] = en.def;
            if (logs)
                logs->push_back("flags.reset key=" + ks + " from=" + lf_q(redact_val(en.priv, cur.str())) +
                                " to=" + lf_q(redact_val(en.priv, en.def.str())) + " why=" + lf_q(why) + " adopted=1");
            return true;
        }
        if (ext_adopted)
        {
            if (ext_own == en.def && ext_own.k == en.def.k)
                return false;
            if (g_hc_hook.set_own)
                g_hc_hook.set_own(ks, en.def);
            if (logs)
                logs->push_back("flags.reset key=" + ks + " from=" + lf_q(redact_val(en.priv, ext_own.str())) +
                                " to=" + lf_q(redact_val(en.priv, en.def.str())) + " why=" + lf_q(why) + " adopted=1");
            return true;
        }
        if (en.v == en.def && en.v.k == en.def.k)
            return false;
        Val before = en.v;
        en.v = en.def;
        en.sync_atomics();
        if (logs)
            logs->push_back("flags.reset key=" + ks + " from=" + lf_q(redact_val(en.priv, before.str())) +
                            " to=" + lf_q(redact_val(en.priv, en.def.str())) + " why=" + lf_q(why));
        note = {ks, std::move(before), en.def};
        cb = g_notify;
        changed = true;
        notify = true;
    }
    if (notify)
    {
        if (cb)
            cb(note.k, note.before, note.after);
        else if ((k == "nloglvl" || k == "nlogdebug") && this == &flags())
            sync_log_flags();
    }
    return changed;
}

static std::set<std::string> hc_set(const std::string &keys)
{
    std::set<std::string> t;
    size_t i = 0;
    while (i < keys.size())
    {
        while (i < keys.size() && is_lua_space(keys[i]))
            ++i;
        size_t b = i;
        while (i < keys.size() && !is_lua_space(keys[i]))
            ++i;
        if (i > b)
            t.insert(keys.substr(b, i - b));
    }
    return t;
}

static void hc_give_back_locked(Flags &f, std::string_view why, std::string_view only, std::vector<std::string> *logs,
                                std::vector<FlagNote> &notes)
{
    std::vector<std::string> ch;
    for (auto it = f.ad.begin(); it != f.ad.end();)
    {
        if (only.empty() || only == it->first)
        {
            const std::string k = it->first;
            Val hv = it->second;
            auto oi = f.own.find(k);
            Val ov = oi == f.own.end() ? Val{} : oi->second;
            if (oi != f.own.end())
            {
                FlagEnt &e = f.ent(k);
                Val before = e.v;
                e.v = ov;
                e.sync_atomics();
                if (before != ov)
                    notes.push_back({k, std::move(before), ov});
            }
            const bool priv = is_priv_locked(f, k);
            ch.push_back(k + ":" + redact_val(priv, hv.str()) + "->" + redact_val(priv, ov.str()));
            if (oi != f.own.end())
                f.own.erase(oi);
            it = f.ad.erase(it);
        }
        else
            ++it;
    }
    std::sort(ch.begin(), ch.end());
    if (!ch.empty() && logs)
    {
        std::string t;
        for (size_t j = 0; j < ch.size(); ++j)
            t += (j ? "," : "") + ch[j];
        logs->push_back("flags.hc_revert why=" + lf_q(why) + " keys=" + lf_q(t));
    }
}

void Flags::hc_give_back(std::string_view why, std::string_view only, std::vector<std::string> *logs)
{
    std::vector<FlagNote> notes;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        hc_give_back_locked(*this, why, only, logs, notes);
    }
    fire_notes(notes);
}

int Flags::hc_adopt(std::string_view rest, const std::string &hc_keys, std::vector<std::string> *logs,
                    const std::string &peer_id, std::string &sum_key)
{
    int n = 0;
    std::vector<FlagNote> notes;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        static std::string cached_keys;
        static std::set<std::string> set;
        if (cached_keys != hc_keys)
        {
            cached_keys = hc_keys;
            set = hc_set(hc_keys);
        }
        std::set<std::string> seenk;
        size_t i = 0;
        while (i < rest.size())
        {
            size_t kb = i;
            while (i < rest.size() && (is_w(rest[i]) || rest[i] == '_'))
                ++i;
            if (i == kb || i >= rest.size() || rest[i] != '=')
            {
                i = kb + 1;
                continue;
            }
            std::string k(rest.substr(kb, i - kb));
            ++i;
            size_t vb = i;
            while (i < rest.size() && rest[i] != ';')
                ++i;
            std::string v(rest.substr(vb, i - vb));
            auto it = m.find(k);
            if (!set.count(k) || it == m.end() || it->second.v.k == Val::nil || seenk.count(k))
                continue;
            Val cur = it->second.v;
            Val hv;
            if (cur.k == Val::s)
                hv = Val::S(v);
            else if (!lua_tonumber(v, hv))
                continue;
            seenk.insert(k);
            ++n;
            auto oi = own.find(k);
            if (ad.count(k) && oi != own.end() && hv == oi->second)
            {
                it->second.v = hv;
                it->second.sync_atomics();
                ad.erase(k);
                own.erase(k);
                if (logs)
                    logs->push_back("flags.hc_match key=" + k + " val=" + lf_q(redact_val(it->second.priv, hv.str())) +
                                    " prev=" + lf_q(redact_val(it->second.priv, cur.str())));
                if (cur != hv)
                    notes.push_back({k, cur, hv});
            }
            else if (cur != hv)
            {
                if (!ad.count(k))
                    own[k] = cur;
                it->second.v = hv;
                it->second.sync_atomics();
                ad[k] = hv;
                if (logs)
                    logs->push_back("flags.hc_adopt key=" + k +
                                    " from=" + lf_q(redact_val(it->second.priv, cur.str())) +
                                    " to=" + lf_q(redact_val(it->second.priv, hv.str())) +
                                    " local=" + lf_q(redact_val(it->second.priv, own[k].str())));
                notes.push_back({k, cur, hv});
            }
        }
        std::vector<std::string> gone;
        for (auto &[k, v] : ad)
            if (!seenk.count(k))
                gone.push_back(k);
        for (auto &k : gone)
            hc_give_back_locked(*this, "host_dropped_" + k, k, logs, notes);
        if (sum_key != peer_id)
        {
            sum_key = peer_id;
            if (logs)
            {
                char b[256];
                std::snprintf(b, sizeof b, "flags.hc_sync count=%d diff=%d peer=%s", n, (int)ad.size(),
                              peer_id.empty() ? "none" : lf_q(peer_id).c_str());
                logs->push_back(b);
            }
        }
    }
    fire_notes(notes);
    return n;
}

static bool parse_typed_val(std::string_view ty, std::string_view raw, Val &v)
{
    if (ty == "i")
    {
        Val t;
        if (!lua_tonumber(raw, t))
            return false;
        v = Val::I(t.integer());
        return true;
    }
    if (ty == "f")
    {
        Val t;
        if (!lua_tonumber(raw, t))
            return false;
        v = Val::F(t.num());
        return true;
    }
    if (ty == "s")
    {
        v = Val::S(std::string(raw));
        return true;
    }
    if (ty == "b")
    {
        v = Val::I(raw == "true" || raw == "1" ? 1 : 0);
        return true;
    }
    return false;
}

struct RoleDefs
{
    bool ok = false;
    std::map<std::string, Val> base, host, client;
};
static RoleDefs &role_defs()
{
    static RoleDefs d;
    return d;
}

int flags_role_switch(Flags &f, const std::string &to, std::vector<std::string> *logs)
{
    std::vector<FlagNote> notes;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        RoleDefs &d = role_defs();
        if (!d.ok)
            return 0;
        const std::map<std::string, Val> *t = to == "host" ? &d.host : to == "client" ? &d.client : nullptr;
        std::vector<std::string> kept;
        for (auto &[k, b] : d.base)
        {
            Val nd = b;
            if (t)
            {
                auto it = t->find(k);
                if (it != t->end())
                    nd = it->second;
            }
            if (nd.k == Val::nil)
                continue;
            FlagEnt &e = f.ent(k);
            if (e.has_def && e.def == nd && e.def.k == nd.k)
                continue;
            Val od = e.def;
            bool adopted = f.ad.count(k) != 0;
            bool follow = !adopted && (!e.has_def || e.v == od);
            e.def = nd;
            e.has_def = true;
            if (adopted)
            {
                auto oi = f.own.find(k);
                if (oi != f.own.end() && oi->second == od)
                    oi->second = nd;
                kept.push_back(k + "=host");
                continue;
            }
            if (!follow)
            {
                kept.push_back(k + "=" + redact_val(e.priv, e.v.str()));
                continue;
            }
            Val before = e.v;
            e.v = nd;
            e.sync_atomics();
            notes.push_back({k, std::move(before), nd});
        }
        if (logs && to == "client")
            for (const auto &[k, e] : f.m)
                if (e.hc && e.has_def && e.v != e.def && f.ad.count(k) == 0)
                    hc_local_warn(logs, k, e, e.v, "role_client", false);
        if (logs)
        {
            std::string a, b;
            for (auto &n : notes)
            {
                const bool priv = is_priv_locked(f, n.k);
                a += (a.empty() ? "" : ",") + n.k + ":" + redact_val(priv, n.before.str()) + "->" +
                     redact_val(priv, n.after.str());
            }
            for (auto &k : kept)
                b += (b.empty() ? "" : ",") + k;
            logs->push_back("flags.role_defaults role=" + to + " changed=" + std::to_string(notes.size()) +
                            (a.empty() ? "" : " list=" + lf_q(a)) + (b.empty() ? "" : " kept=" + lf_q(b)));
        }
    }
    fire_notes(notes);
    return (int)notes.size();
}

std::string Flags::hc_keys() const
{
    std::vector<std::string> keys;
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        keys.reserve(128);
        for (const auto &[k, e] : m)
            if (e.hc)
                keys.push_back(k);
    }
    std::sort(keys.begin(), keys.end());
    std::string out;
    for (size_t i = 0; i < keys.size(); ++i)
    {
        if (i)
            out += ' ';
        out += keys[i];
    }
    return out;
}

bool load_default_tables(Flags &f, std::vector<std::string> *logs)
{
    std::string text;
    if (!data("flags.tsv", text))
    {
        if (logs)
            logs->push_back("flags.load ok=0 file=flags.tsv err=not_found");
        return false;
    }
    RoleDefs &rd = role_defs();
    rd = RoleDefs{};
    const std::string &ro = x0::role();
    int total = 0, rdiff = 0, appliedRole = 0;
    bool first = true;
    for (auto &ln : split(text, '\n', false))
    {
        if (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        if (ln.empty())
            continue;
        if (first)
        {
            first = false;
            if (ln.rfind("key\t", 0) == 0)
                continue;
        }
        auto c = split(ln, '\t', true);
        if (c.size() < 3 || c[0].empty())
            continue;
        Val baseV;
        if (!parse_typed_val(c[1], c[2], baseV))
            continue;
        const std::string &k = c[0];
        f.set_default(k, baseV, true);
        {
            std::lock_guard<std::recursive_mutex> g(g_flags_mu);
            FlagEnt &e = f.ent(k);
            e.scope = c.size() >= 6 && !c[5].empty() ? c[5] : "internal";
            e.hc = c.size() >= 7 && c[6] == "1";
            e.priv = c.size() >= 8 && c[7] == "1";
        }
        Val hv, cv;
        bool hasH = c.size() >= 4 && !c[3].empty() && parse_typed_val(c[1], c[3], hv);
        bool hasC = c.size() >= 5 && !c[4].empty() && parse_typed_val(c[1], c[4], cv);
        if (hasH || hasC)
        {
            rd.base[k] = baseV;
            if (hasH)
                rd.host[k] = hv;
            if (hasC)
                rd.client[k] = cv;
            ++rdiff;
            if (ro == "host" && hasH)
            {
                f.set_default(k, hv, true);
                ++appliedRole;
            }
            else if (ro == "client" && hasC)
            {
                f.set_default(k, cv, true);
                ++appliedRole;
            }
        }
        ++total;
    }
    rd.ok = true;
    if (logs)
    {
        char t[256];
        std::snprintf(t, sizeof t, "flags.load ok=1 file=flags.tsv total=%d role_diffs=%d role=%s applied=%d", total,
                      rdiff, ro.c_str(), appliedRole);
        logs->push_back(t);
    }
    return total > 0;
}
} // namespace x0::in

namespace x0
{
namespace
{
struct FlagCbEnt
{
    Mod m;
    std::string key;
    FlagCb cb;
};
std::vector<FlagCbEnt> &flag_cbs()
{
    static std::vector<FlagCbEnt> v;
    return v;
}
std::vector<std::string> &flag_logs()
{
    static std::vector<std::string> v;
    return v;
}
std::once_flag g_notify_init;
void ensure_notify()
{
    std::call_once(g_notify_init, [] {
        in::flags_set_notify([](const std::string &k, const Val &a, const Val &b) {
            if (k == "nloglvl" || k == "nlogdebug")
                in::sync_log_flags();
            auto &cbs = flag_cbs();
            for (size_t i = 0; i < cbs.size(); ++i)
            {
                const auto c = cbs[i];
                if (!(c.key.empty() || c.key == k))
                    continue;
                if (c.m != Mod::x0 && !port(c.m))
                    continue;
                try
                {
                    c.cb(k, a, b);
                }
                catch (...)
                {
                    log(LogLevel::Error,
                        "flags.cb_err mod=" + std::string(mod_name(c.m)) + " key=" + k + " err=exception");
                }
            }
        });
    });
}
void flush_logs()
{
    auto &v = flag_logs();
    for (auto &l : v)
    {
        // Unknown keys need attention, so they flush at Warn; every other flag diagnostic stays at Info.
        if (l.starts_with("flags.unknown ") || l.starts_with("flags.hc_local "))
            log(LogLevel::Warn, l);
        else
            log(l);
    }
    v.clear();
}
struct FlagFileSig
{
    bool exists = false;
    uint64_t mtime = 0;
    uint64_t size = 0;
    bool operator==(const FlagFileSig &) const = default;
};

FlagFileSig stat_flags_file()
{
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(bridge_file(L"flags.txt").c_str(), GetFileExInfoStandard, &a))
        return {};
    return {true, ((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime,
            ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow};
}

double g_lastStat = -100;
FlagFileSig g_sig{};
bool g_loaded = false;
bool g_applied = false;

void note_dyn_flag(std::string_view key)
{
    in::g_flagDynCalls.fetch_add(1, std::memory_order_relaxed);
    if (!nola::diag::enabled() || on_game_thread())
        return;
    thread_local bool in_note = false;
    if (in_note)
        return;
    in_note = true;
    nola::diag::note("FLG|hot|" + std::string(key), "off_gt", now(), [&] {
        return "flags.unpinned_hot key=" + in::lf_q(key) + " on_gt=0 tid=" + std::to_string(GetCurrentThreadId()) +
               " hint=use_x0_Flag";
    });
    in_note = false;
}
std::string summary_line()
{
    static const char *const ks[] = {"clientalife", "playergod", "godtoggle", "godtest", "godlayers",  "autocontinue",
                                     "autobridge",  "autowalk",  "beacon",    "anim",    "ctrlrot",    "disablemove",
                                     "velwrite",    "compvel",   "readopt",   "diag",    "revalidate", "maxdist",
                                     "rotate",      "hz",        "avatar",    "god",     "nodamage",   "avatarmode",
                                     "avdebug",     "avground"};
    std::string t = "flags.summary";
    for (const char *k : ks)
    {
        const Val *v = in::flags().find(k);
        t += std::string(" ") + k + "=" + (v ? in::lf_q(v->str()) : std::string("nil"));
    }
    return t;
}
} // namespace

Val flag(std::string_view key)
{
    auto &f = in::flags();
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    auto it = f.m.find(key);
    return it != f.m.end() ? it->second.v : Val{};
}
int64_t fi(std::string_view key, int64_t def)
{
    note_dyn_flag(key);
    auto &f = in::flags();
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    auto it = f.m.find(key);
    return (it != f.m.end() && it->second.v.k != Val::nil) ? it->second.v.integer() : def;
}
double fd(std::string_view key, double def)
{
    note_dyn_flag(key);
    auto &f = in::flags();
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    auto it = f.m.find(key);
    return (it != f.m.end() && it->second.v.k != Val::nil) ? it->second.v.num() : def;
}
std::string fs(std::string_view key, std::string_view def)
{
    auto &f = in::flags();
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    auto it = f.m.find(key);
    return (it != f.m.end() && it->second.v.k != Val::nil) ? it->second.v.str() : std::string(def);
}
bool fon(std::string_view key)
{
    note_dyn_flag(key);
    auto &f = in::flags();
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    auto it = f.m.find(key);
    return it != f.m.end() && it->second.v.k != Val::nil && it->second.v.k != Val::s && it->second.v.num() == 1;
}
void fset(std::string_view key, const Val &v, std::string_view why)
{
    ensure_notify();
    in::flags().set(key, v, &flag_logs(), why);
    flush_logs();
}
bool freset(std::string_view key, std::string_view why)
{
    ensure_notify();
    bool ok = in::flags().reset_to_default(key, &flag_logs(), why);
    flush_logs();
    return ok;
}
void on_flag(Mod m, std::string_view key, FlagCb cb)
{
    ensure_notify();
    flag_cbs().push_back({m, std::string(key), std::move(cb)});
}
const void *Flag::res() const
{
    const uint32_t curEp = in::g_flagMapEpoch.load(std::memory_order_acquire);
    const uint32_t myEp = epoch_.load(std::memory_order_acquire);
    const void *p = p_.load(std::memory_order_acquire);
    if (p && myEp == curEp)
        return p;
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    const uint32_t ep2 = in::g_flagMapEpoch.load(std::memory_order_acquire);
    p = &in::flags().ent(key_);
    p_.store(p, std::memory_order_release);
    epoch_.store(ep2, std::memory_order_release);
    return p;
}
int64_t Flag::i() const
{
    const auto *e = static_cast<const in::FlagEnt *>(res());
    return e->ak.load(std::memory_order_acquire) == Val::nil ? defI_ : e->ai.load(std::memory_order_relaxed);
}
double Flag::d() const
{
    const auto *e = static_cast<const in::FlagEnt *>(res());
    return e->ak.load(std::memory_order_acquire) == Val::nil ? defD_ : e->ad.load(std::memory_order_relaxed);
}
bool Flag::on() const
{
    const auto *e = static_cast<const in::FlagEnt *>(res());
    const uint8_t k = e->ak.load(std::memory_order_acquire);
    if (k == Val::nil)
        return defD_ == 1.0;
    return k != Val::s && e->ad.load(std::memory_order_relaxed) == 1.0;
}
std::string Flag::s() const
{
    const auto *e = static_cast<const in::FlagEnt *>(res());
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    return e->v.k == Val::nil ? std::string() : e->v.str();
}
} // namespace x0

namespace x0
{
namespace
{
struct RoleHook
{
    RoleHook()
    {
        on_role(Mod::x0, [](const std::string &, const std::string &to) {
            if (!g_loaded)
                return;
            ensure_notify();
            in::flags_role_switch(in::flags(), to, &flag_logs());
            flush_logs();
        });
    }
} g_roleHook;
} // namespace
} // namespace x0

namespace x0::in
{
// A failed flags.tsv load is retried at most once per kTablesRetryS seconds rather than re-read and re-logged on every
// tick. flags_reset() clears the retry time.
constexpr double kTablesRetryS = 5.0;
static bool ensure_tables(Flags &F, double t)
{
    if (g_tablesLoaded || t < g_tablesRetryAt)
        return g_tablesLoaded;
    g_tablesLoaded = load_default_tables(F, &flag_logs());
    if (!g_tablesLoaded)
        g_tablesRetryAt = t + kTablesRetryS;
    return g_tablesLoaded;
}

std::string hc_keys()
{
    auto &F = flags();
    ensure_tables(F, x0::now());
    return F.hc_keys();
}

void sync_log_flags()
{
    static LogLevel lastValid = LogLevel::Info;
    static std::string lastBad;
    auto &F = flags();
    int64_t dbg = 0;
    std::string lvlStr = "info";
    {
        std::lock_guard<std::recursive_mutex> g(g_flags_mu);
        if (const Val *v = F.find("nlogdebug"))
            dbg = v->integer();
        if (const Val *v = F.find("nloglvl"))
            lvlStr = v->str();
    }
    LogLevel parsed = lastValid;
    if (!lvlStr.empty())
    {
        if (::nola::parse_log_level(lvlStr, parsed))
        {
            lastValid = parsed;
            lastBad.clear();
        }
        else if (lvlStr != lastBad)
        {
            lastBad = lvlStr;
            logf(LogLevel::Warn, "flags.invalid key=nloglvl val=%s keep=%s", lf_q(lvlStr).c_str(),
                 ::nola::log_level_name(lastValid));
        }
    }
    const bool diagOn = (dbg != 0) || (parsed == LogLevel::Debug);
    const LogLevel eff = (dbg != 0) ? LogLevel::Debug : parsed;
    ::nola::diag::set_enabled(diagOn);
    set_log_level(eff);
}

void flags_reset()
{
    std::lock_guard<std::recursive_mutex> g(g_flags_mu);
    g_flagMapEpoch.fetch_add(1, std::memory_order_acq_rel);
    Flags &f = flags();
    if (!f.m.empty())
        g_retiredFlagMaps.push_back(std::move(f.m));
    f.m.clear();
    f.own.clear();
    f.ad.clear();
    f.last_dup_sig.clear();
    f.dup_defaults.clear();
    g_unk_seen.clear();
    g_tablesLoaded = false;
    g_tablesRetryAt = 0;
    g_loaded = false;
    g_applied = false;
    g_lastStat = -100;
    g_sig = {};
}

void flags_poll(double t, bool force)
{
    ensure_notify();
    auto &F = flags();
    bool loadedNow = false;
    if (!g_tablesLoaded)
        loadedNow = ensure_tables(F, t);
    if (!g_loaded)
    {
        g_loaded = true;
        force = true;
    }
    bool read = force;
    FlagFileSig stat_sig = g_sig;
    bool have_stat = false;
    if (!read && t - g_lastStat >= 1)
    {
        g_lastStat = t;
        have_stat = true;
        stat_sig = stat_flags_file();
        if (stat_sig != g_sig)
            read = true;
    }
    if (read)
    {
        g_lastStat = t;
        g_sig = have_stat ? stat_sig : stat_flags_file();
        // A live edit re-arms the unknown-key warning, so a typo the edit introduces is reported once.
        g_unk_seen.clear();
        static const Flag f_cpp_port{"cpp_port"};
        std::string text;
        if (read_text(bridge_file(L"flags.txt"), text))
            F.apply_text(text, &flag_logs(), g_applied && f_cpp_port.i() == 1);
        if (!g_applied)
        {
            g_applied = true;
            if (f_cpp_port.i() == 1)
                flag_logs().push_back(summary_line());
        }
    }
    if (loadedNow || read)
        sync_log_flags();
    flush_logs();
}
} // namespace x0::in

namespace x0
{
std::string redact_flag_val(std::string_view key, std::string_view raw)
{
    std::lock_guard<std::recursive_mutex> g(in::g_flags_mu);
    return in::redact_val(in::is_priv_locked(in::flags(), key), raw);
}
} // namespace x0
