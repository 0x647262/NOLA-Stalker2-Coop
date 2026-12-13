// Relay core: JSON/proto codec, deflate, SX save transfer, fragmentation ring, discovery.
#include "s2r_net_internal.h"
#include "nola_hash.h"
// nola_hash.h undefines `far`, which Winsock's FAR/FD_SET macros expand to.
#ifndef far
#define far
#endif

namespace s2r
{
double p1_now()
{
    return nola::diag::now();
}

uint64_t sid_hash_xxh64(std::string_view sid)
{
    return sid.empty() ? 0 : nola::hash::xxh64(sid.data(), sid.size());
}

std::string lf_quote(std::string_view s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return std::string(s);
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back((char)c);
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back((char)c);
    }
    o.push_back('"');
    return o;
}

std::string fmt(const char *f, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, f);
    int n = std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    if (n < 0)
        return {};
    if (n < (int)sizeof(buf))
        return std::string(buf, (size_t)n);
    std::string big((size_t)n + 1, '\0');
    va_start(ap, f);
    std::vsnprintf(big.data(), big.size(), f, ap);
    va_end(ap);
    big.resize((size_t)n);
    return big;
}

double clock_s()
{
    return sock::clock_s();
}

std::string narrow(const std::wstring &w)
{
    return nola::utf::w2u(w);
}

std::wstring widen(const std::string &s)
{
    return nola::utf::u2w(s);
}

namespace js
{
V V::Str(std::string v)
{
    V r;
    r.t = string;
    r.s = std::move(v);
    return r;
}
V V::Int(int64_t v)
{
    V r;
    r.t = integer;
    r.s = std::to_string(v);
    return r;
}
V V::Real(double v)
{
    V r;
    r.t = real;
    r.d = v;
    return r;
}
V V::Arr()
{
    V r;
    r.t = array;
    return r;
}
V V::Object()
{
    V r;
    r.t = object;
    return r;
}

static double digits_to_double(const std::string &s)
{
    double x = 0;
    auto r = std::from_chars(s.data(), s.data() + s.size(), x);
    if (r.ec == std::errc::result_out_of_range)
        x = std::strtod(s.c_str(), nullptr);
    return x;
}

double V::num() const
{
    if (t == boolean)
        return b ? 1.0 : 0.0;
    if (t == real)
        return d;
    if (t == integer)
        return digits_to_double(s);
    return 0;
}

const V *V::get(std::string_view k) const
{
    if (t != object)
        return nullptr;
    for (auto &kv : o)
        if (kv.first == k)
            return &kv.second;
    return nullptr;
}
V *V::get(std::string_view k)
{
    if (t != object)
        return nullptr;
    for (auto &kv : o)
        if (kv.first == k)
            return &kv.second;
    return nullptr;
}
void V::set(std::string_view k, V v)
{
    if (V *p = get(k))
    {
        *p = std::move(v);
        return;
    }
    o.emplace_back(std::string(k), std::move(v));
}
bool V::pop(std::string_view k, V *out)
{
    if (t != object)
        return false;
    for (auto it = o.begin(); it != o.end(); ++it)
        if (it->first == k)
        {
            if (out)
                *out = std::move(it->second);
            o.erase(it);
            return true;
        }
    return false;
}

bool utf8_valid(std::string_view s)
{
    size_t i = 0, n = s.size();
    const uint8_t *p = reinterpret_cast<const uint8_t *>(s.data());
    while (i < n)
    {
        uint8_t c = p[i];
        if (c < 0x80)
        {
            ++i;
            continue;
        }
        int len;
        uint32_t cp;
        if (c >= 0xC2 && c <= 0xDF)
            len = 2, cp = c & 0x1F;
        else if (c >= 0xE0 && c <= 0xEF)
            len = 3, cp = c & 0x0F;
        else if (c >= 0xF0 && c <= 0xF4)
            len = 4, cp = c & 0x07;
        else
            return false;
        if (i + (size_t)len > n)
            return false;
        for (int k = 1; k < len; ++k)
        {
            if ((p[i + k] & 0xC0) != 0x80)
                return false;
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        if (len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)))
            return false;
        if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))
            return false;
        i += (size_t)len;
    }
    return true;
}

static void put_cp(std::string &o, uint32_t cp)
{
    if (cp < 0x80)
        o.push_back((char)cp);
    else if (cp < 0x800)
    {
        o.push_back((char)(0xC0 | (cp >> 6)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        o.push_back((char)(0xE0 | (cp >> 12)));
        o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    }
    else
    {
        o.push_back((char)(0xF0 | (cp >> 18)));
        o.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

static uint32_t get_cp(const std::string &s, size_t &i)
{
    uint8_t c = (uint8_t)s[i];
    if (c < 0x80)
    {
        ++i;
        return c;
    }
    int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    uint32_t cp = len == 4 ? (c & 0x07u) : len == 3 ? (c & 0x0Fu) : len == 2 ? (c & 0x1Fu) : c;
    size_t k = 1;
    for (; k < (size_t)len && i + k < s.size(); ++k)
        cp = (cp << 6) | ((uint8_t)s[i + k] & 0x3Fu);
    i += k;
    return cp;
}

struct Parser
{
    const char *p;
    const char *e;
    const char *b;
    std::string err;
    void ws()
    {
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
            ++p;
    }
    bool fail(const char *what)
    {
        if (err.empty())
            err = fmt("%s: char %lld", what, (long long)(p - b));
        return false;
    }
    static int hexv(char c)
    {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    }
    bool hex4(const char *q, uint32_t &v)
    {
        if (e - q < 4)
            return false;
        v = 0;
        for (int k = 0; k < 4; ++k)
        {
            int h = hexv(q[k]);
            if (h < 0)
                return false;
            v = (v << 4) | (uint32_t)h;
        }
        return true;
    }
    bool str(std::string &out)
    {
        ++p;
        while (true)
        {
            if (p >= e)
                return fail("Unterminated string starting at");
            const char *run = p;
            while (p < e)
            {
                unsigned char u = (unsigned char)*p;
                if (u == '"' || u == '\\' || u < 0x20)
                    break;
                ++p;
            }
            if (p > run)
                out.append(run, (size_t)(p - run));
            if (p >= e)
                return fail("Unterminated string starting at");
            char c = *p;
            if (c == '"')
            {
                ++p;
                return true;
            }
            if ((uint8_t)c < 0x20)
                return fail("Invalid control character at");
            ++p;
            if (p >= e)
                return fail("Unterminated string starting at");
            char x = *p++;
            switch (x)
            {
            case '"':
                out.push_back('"');
                break;
            case '\\':
                out.push_back('\\');
                break;
            case '/':
                out.push_back('/');
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                uint32_t cp;
                if (!hex4(p, cp))
                    return fail("Invalid \\uXXXX escape");
                p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && e - p >= 7 && p[0] == '\\' && p[1] == 'u')
                {
                    uint32_t c2;
                    if (!hex4(p + 2, c2))
                        return fail("Invalid \\uXXXX escape");
                    if (c2 >= 0xDC00 && c2 <= 0xDFFF)
                    {
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (c2 - 0xDC00));
                        p += 6;
                    }
                }
                put_cp(out, cp);
                break;
            }
            default:
                --p;
                return fail("Invalid \\escape");
            }
        }
    }
    bool number(V &v)
    {
        const char *s = p;
        const char *q = p;
        if (q < e && *q == '-')
            ++q;
        if (q < e && *q >= '1' && *q <= '9')
        {
            while (q < e && *q >= '0' && *q <= '9')
                ++q;
        }
        else if (q < e && *q == '0')
            ++q;
        else
            return fail("Expecting value");
        bool isf = false;
        if (q + 1 < e && *q == '.' && q[1] >= '0' && q[1] <= '9')
        {
            isf = true;
            q += 2;
            while (q < e && *q >= '0' && *q <= '9')
                ++q;
        }
        if (q < e && (*q == 'e' || *q == 'E'))
        {
            const char *save = q;
            ++q;
            if (q < e && (*q == '+' || *q == '-'))
                ++q;
            const char *ds = q;
            while (q < e && *q >= '0' && *q <= '9')
                ++q;
            if (q == ds)
                q = save;
            else
                isf = true;
        }
        std::string txt(s, q);
        p = q;
        if (isf)
        {
            v.t = V::real;
            v.d = digits_to_double(txt);
            return true;
        }
        size_t nd = txt.size() - (txt[0] == '-' ? 1 : 0);
        if (nd > 4300)
            return fail("Exceeds the limit (4300 digits) for integer string conversion");
        if (txt == "-0")
            txt = "0";
        v.t = V::integer;
        v.s = std::move(txt);
        return true;
    }
    bool lit(const char *w)
    {
        size_t n = std::strlen(w);
        if ((size_t)(e - p) >= n && std::memcmp(p, w, n) == 0)
        {
            p += n;
            return true;
        }
        return false;
    }
    // Every packer in this repo nests at most three containers deep; anything beyond kMaxDepth is hostile input.
    static constexpr int kMaxDepth = 64;

    bool value(V &v, int depth)
    {
        if (p >= e)
            return fail("Expecting value");
        char c = *p;
        if ((c == '{' || c == '[') && depth >= kMaxDepth)
            return fail("maximum recursion depth exceeded");
        if (c == '"')
        {
            v.t = V::string;
            return str(v.s);
        }
        if (c == '{')
        {
            v.t = V::object;
            ++p;
            ws();
            if (p < e && *p == '}')
            {
                ++p;
                return true;
            }
            while (true)
            {
                if (p >= e || *p != '"')
                    return fail("Expecting property name enclosed in double quotes");
                std::string k;
                if (!str(k))
                    return false;
                ws();
                if (p >= e || *p != ':')
                    return fail("Expecting ':' delimiter");
                ++p;
                ws();
                V item;
                if (!value(item, depth + 1))
                    return false;
                if (V *ex = v.get(k))
                    *ex = std::move(item);
                else
                    v.o.emplace_back(std::move(k), std::move(item));
                ws();
                if (p < e && *p == '}')
                {
                    ++p;
                    return true;
                }
                if (p >= e || *p != ',')
                    return fail("Expecting ',' delimiter");
                ++p;
                ws();
            }
        }
        if (c == '[')
        {
            v.t = V::array;
            ++p;
            ws();
            if (p < e && *p == ']')
            {
                ++p;
                return true;
            }
            while (true)
            {
                V item;
                if (!value(item, depth + 1))
                    return false;
                v.a.push_back(std::move(item));
                ws();
                if (p < e && *p == ']')
                {
                    ++p;
                    return true;
                }
                if (p >= e || *p != ',')
                    return fail("Expecting ',' delimiter");
                ++p;
                ws();
            }
        }
        if (c == 'n' && lit("null"))
        {
            v.t = V::null;
            return true;
        }
        if (c == 't' && lit("true"))
        {
            v.t = V::boolean;
            v.b = true;
            return true;
        }
        if (c == 'f' && lit("false"))
        {
            v.t = V::boolean;
            v.b = false;
            return true;
        }
        if (c == 'N' && lit("NaN"))
        {
            v.t = V::real;
            v.d = std::numeric_limits<double>::quiet_NaN();
            return true;
        }
        if (c == 'I' && lit("Infinity"))
        {
            v.t = V::real;
            v.d = std::numeric_limits<double>::infinity();
            return true;
        }
        if (c == '-' && lit("-Infinity"))
        {
            v.t = V::real;
            v.d = -std::numeric_limits<double>::infinity();
            return true;
        }
        return number(v);
    }
};

static bool parse_checked(std::string_view text, V &out, std::string *err)
{
    out = V{};
    Parser ps{text.data(), text.data() + text.size(), text.data(), {}};
    ps.ws();
    if (!ps.value(out, 0))
    {
        if (err)
            *err = ps.err;
        return false;
    }
    ps.ws();
    if (ps.p != ps.e)
    {
        ps.fail("Extra data");
        if (err)
            *err = ps.err;
        return false;
    }
    return true;
}

bool parse(std::string_view text, V &out, std::string *err)
{
    out = V{};
    if (!utf8_valid(text))
    {
        if (err)
            *err = "invalid utf-8";
        return false;
    }
    return parse_checked(text, out, err);
}

static void append_float_repr(double x, std::string &out)
{
    if (std::isnan(x))
    {
        out += "nan";
        return;
    }
    if (std::isinf(x))
    {
        out += x > 0 ? "inf" : "-inf";
        return;
    }
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof(buf), x, std::chars_format::scientific);
    const char *p = buf;
    const char *end = r.ptr;
    if (p < end && *p == '-')
    {
        out.push_back('-');
        ++p;
    }
    const char *ep = p;
    while (ep < end && *ep != 'e')
        ++ep;
    char digits[64];
    int n = 0;
    for (const char *k = p; k < ep; ++k)
        if (*k != '.')
            digits[n++] = *k;
    int ex = 0;
    if (ep < end)
    {
        const char *es = ep + 1;
        bool neg = false;
        if (es < end && (*es == '-' || *es == '+'))
        {
            neg = (*es == '-');
            ++es;
        }
        while (es < end && *es >= '0' && *es <= '9')
        {
            ex = ex * 10 + (*es - '0');
            ++es;
        }
        if (neg)
            ex = -ex;
    }
    int decpt = ex + 1;
    if (decpt <= -4 || decpt > 16)
    {
        out.push_back(digits[0]);
        if (n > 1)
        {
            out.push_back('.');
            out.append(digits + 1, (size_t)(n - 1));
        }
        int e2 = decpt - 1;
        char eb[16];
        int el = std::snprintf(eb, sizeof(eb), "e%c%02d", e2 < 0 ? '-' : '+', e2 < 0 ? -e2 : e2);
        out.append(eb, (size_t)el);
        return;
    }
    if (decpt <= 0)
    {
        out.append("0.", 2);
        out.append((size_t)(-decpt), '0');
        out.append(digits, (size_t)n);
    }
    else if (decpt >= n)
    {
        out.append(digits, (size_t)n);
        out.append((size_t)(decpt - n), '0');
        out.append(".0", 2);
    }
    else
    {
        out.append(digits, (size_t)decpt);
        out.push_back('.');
        out.append(digits + decpt, (size_t)(n - decpt));
    }
}

std::string float_repr(double x)
{
    std::string out;
    out.reserve(24);
    append_float_repr(x, out);
    return out;
}

static void dump_str(const std::string &s, std::string &o)
{
    static const char *hx = "0123456789abcdef";
    o.push_back('"');
    size_t i = 0;
    while (i < s.size())
    {
        // Bulk-copy the run of printable ASCII that needs no escape.
        size_t run = i;
        while (run < s.size())
        {
            const uint8_t ch = static_cast<uint8_t>(s[run]);
            if (ch < 0x20 || ch >= 0x7F || ch == '"' || ch == '\\')
                break;
            ++run;
        }
        if (run != i)
        {
            o.append(s, i, run - i);
            i = run;
            continue;
        }
        uint32_t cp = get_cp(s, i);
        switch (cp)
        {
        case '"':
            o += "\\\"";
            continue;
        case '\\':
            o += "\\\\";
            continue;
        case '\n':
            o += "\\n";
            continue;
        case '\r':
            o += "\\r";
            continue;
        case '\t':
            o += "\\t";
            continue;
        case '\b':
            o += "\\b";
            continue;
        case '\f':
            o += "\\f";
            continue;
        default:
            break;
        }
        if (cp >= 0x20 && cp < 0x7F)
        {
            o.push_back((char)cp);
            continue;
        }
        auto u4 = [&](uint32_t u) {
            o += "\\u";
            o.push_back(hx[(u >> 12) & 0xF]);
            o.push_back(hx[(u >> 8) & 0xF]);
            o.push_back(hx[(u >> 4) & 0xF]);
            o.push_back(hx[u & 0xF]);
        };
        if (cp >= 0x10000)
        {
            uint32_t v = cp - 0x10000;
            u4(0xD800 | (v >> 10));
            u4(0xDC00 | (v & 0x3FF));
        }
        else
            u4(cp);
    }
    o.push_back('"');
}

void dump(const V &v, std::string &o, bool compact)
{
    switch (v.t)
    {
    case V::null:
        o += "null";
        return;
    case V::boolean:
        o += v.b ? "true" : "false";
        return;
    case V::integer:
        o += v.s;
        return;
    case V::real:
        if (std::isnan(v.d))
            o += "NaN";
        else if (std::isinf(v.d))
            o += v.d > 0 ? "Infinity" : "-Infinity";
        else
            append_float_repr(v.d, o);
        return;
    case V::string:
        dump_str(v.s, o);
        return;
    case V::array:
        o.push_back('[');
        for (size_t i = 0; i < v.a.size(); ++i)
        {
            if (i)
                o += compact ? "," : ", ";
            dump(v.a[i], o, compact);
        }
        o.push_back(']');
        return;
    case V::object:
        o.push_back('{');
        for (size_t i = 0; i < v.o.size(); ++i)
        {
            if (i)
                o += compact ? "," : ", ";
            dump_str(v.o[i].first, o);
            o += compact ? ":" : ": ";
            dump(v.o[i].second, o, compact);
        }
        o.push_back('}');
        return;
    }
}

std::string dumps(const V &v, bool compact)
{
    std::string o;
    dump(v, o, compact);
    return o;
}

static std::string str_repr(const std::string &s)
{
    bool sq = s.find('\'') != std::string::npos, dq = s.find('"') != std::string::npos;
    char q = (sq && !dq) ? '"' : '\'';
    std::string o(1, q);
    size_t i = 0;
    while (i < s.size())
    {
        uint32_t cp = get_cp(s, i);
        if (cp == (uint32_t)q || cp == '\\')
        {
            o.push_back('\\');
            o.push_back((char)cp);
        }
        else if (cp == '\t')
            o += "\\t";
        else if (cp == '\n')
            o += "\\n";
        else if (cp == '\r')
            o += "\\r";
        else if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0))
            o += fmt("\\x%02x", cp);
        else if (cp >= 0xD800 && cp <= 0xDFFF)
            o += fmt("\\u%04x", cp);
        else
            put_cp(o, cp);
    }
    o.push_back(q);
    return o;
}

std::string py_repr(const V &v)
{
    switch (v.t)
    {
    case V::null:
        return "None";
    case V::boolean:
        return v.b ? "True" : "False";
    case V::integer:
        return v.s;
    case V::real:
        return float_repr(v.d);
    case V::string:
        return str_repr(v.s);
    case V::array: {
        std::string o = "[";
        for (size_t i = 0; i < v.a.size(); ++i)
        {
            if (i)
                o += ", ";
            o += py_repr(v.a[i]);
        }
        return o + "]";
    }
    case V::object: {
        std::string o = "{";
        for (size_t i = 0; i < v.o.size(); ++i)
        {
            if (i)
                o += ", ";
            o += str_repr(v.o[i].first) + ": " + py_repr(v.o[i].second);
        }
        return o + "}";
    }
    }
    return {};
}

std::string py_str(const V &v)
{
    if (v.t == V::string)
        return v.s;
    return py_repr(v);
}

static bool int_text(const V &v, std::string &out)
{
    if (v.t == V::boolean)
    {
        out = v.b ? "1" : "0";
        return true;
    }
    if (v.t == V::integer)
    {
        out = v.s;
        return true;
    }
    if (v.t == V::real && std::isfinite(v.d) && std::floor(v.d) == v.d && std::fabs(v.d) < 9.2e18)
    {
        out = std::to_string((long long)v.d);
        return true;
    }
    return false;
}

static bool num_eq(const V &a, const V &b)
{
    if (a.t == V::real && b.t == V::real)
        return a.d == b.d;
    if (a.t != V::real && b.t != V::real)
    {
        std::string x, y;
        int_text(a, x);
        int_text(b, y);
        return x == y;
    }
    const V &r = a.t == V::real ? a : b;
    const V &i = a.t == V::real ? b : a;
    std::string x, y;
    if (!int_text(r, x))
        return false;
    int_text(i, y);
    return x == y;
}

bool py_eq(const V &a, const V &b)
{
    if (a.is_num() && b.is_num())
        return num_eq(a, b);
    if (a.t != b.t)
        return false;
    switch (a.t)
    {
    case V::null:
        return true;
    case V::string:
        return a.s == b.s;
    case V::array:
        if (a.a.size() != b.a.size())
            return false;
        for (size_t i = 0; i < a.a.size(); ++i)
            if (!py_eq(a.a[i], b.a[i]))
                return false;
        return true;
    case V::object:
        if (a.o.size() != b.o.size())
            return false;
        for (auto &kv : a.o)
        {
            const V *o = b.get(kv.first);
            if (!o || !py_eq(kv.second, *o))
                return false;
        }
        return true;
    default:
        return false;
    }
}

bool py_lt(const V &a, const V &b, bool *type_error)
{
    if (type_error)
        *type_error = false;
    if (a.is_num() && b.is_num())
    {
        if (a.t != V::real && b.t != V::real)
        {
            std::string x, y;
            int_text(a, x);
            int_text(b, y);
            long long xi = 0, yi = 0;
            auto r1 = std::from_chars(x.data(), x.data() + x.size(), xi);
            auto r2 = std::from_chars(y.data(), y.data() + y.size(), yi);
            if (r1.ec == std::errc() && r2.ec == std::errc())
                return xi < yi;
        }
        return a.num() < b.num();
    }
    if (a.t == V::string && b.t == V::string)
        return a.s < b.s;
    if (type_error)
        *type_error = true;
    return false;
}

bool key_of(const V &v, std::string &out)
{
    switch (v.t)
    {
    case V::null:
        out = "N";
        return true;
    case V::boolean:
    case V::integer: {
        std::string t;
        int_text(v, t);
        out = "i" + t;
        return true;
    }
    case V::real: {
        std::string t;
        if (int_text(v, t))
            out = "i" + t;
        else
            out = "r" + float_repr(v.d);
        return true;
    }
    case V::string:
        out = "s" + v.s;
        return true;
    default:
        return false;
    }
}
} // namespace js

namespace z
{
static const uint32_t *crc_table()
{
    static uint32_t t[256];
    static bool ready = [&] {
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return true;
    }();
    (void)ready;
    return t;
}

uint32_t crc32(std::string_view data, uint32_t crc)
{
    const uint32_t *t = crc_table();
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (unsigned char ch : data)
        c = t[(c ^ ch) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

uint32_t adler32(std::string_view data, uint32_t a)
{
    return nola::zlib::adler32(data, a);
}

#define LBASE nola::zlib::detail::kLBase
#define LEXT nola::zlib::detail::kLExt
#define DBASE nola::zlib::detail::kDBase
#define DEXT nola::zlib::detail::kDExt
#define CLORD nola::zlib::detail::kCLOrd

struct BitW
{
    std::string &o;
    uint64_t acc = 0;
    int n = 0;
    void put(uint32_t v, int bits)
    {
        if (!bits)
            return;
        acc |= (uint64_t)(v & ((1u << bits) - 1)) << n;
        n += bits;
        while (n >= 8)
        {
            o.push_back((char)(acc & 0xFF));
            acc >>= 8;
            n -= 8;
        }
    }
    void align()
    {
        if (n > 0)
            put(0, 8 - n);
    }
};

static void build_lengths(const uint32_t *freq, int nsym, int maxbits, uint8_t *len)
{
    uint32_t f[286];
    std::memcpy(f, freq, (size_t)nsym * sizeof(uint32_t));
    struct Node
    {
        uint64_t w;
        int left, right;
    };
    using Item = std::pair<uint64_t, int>;
    Node nodes[572];
    Item heap[286];
    std::pair<int, int> st[572];
    auto cmp = [](const Item &a, const Item &b) { return a.first > b.first; };
    while (true)
    {
        std::fill(len, len + nsym, (uint8_t)0);
        int nn = 0, hn = 0;
        for (int s = 0; s < nsym; ++s)
            if (f[s])
            {
                nodes[nn] = {f[s], -1 - s, -1};
                heap[hn++] = {((uint64_t)f[s] << 20) | (uint64_t)s, nn};
                ++nn;
            }
        if (hn == 0)
            return;
        if (hn == 1)
        {
            for (int s = 0; s < nsym; ++s)
                if (f[s])
                    len[s] = 1;
            return;
        }
        std::make_heap(heap, heap + hn, cmp);
        uint64_t seq = (uint64_t)nsym;
        while (hn > 1)
        {
            std::pop_heap(heap, heap + hn, cmp);
            Item a = heap[--hn];
            std::pop_heap(heap, heap + hn, cmp);
            Item b = heap[--hn];
            uint64_t w = nodes[a.second].w + nodes[b.second].w;
            nodes[nn] = {w, a.second, b.second};
            heap[hn++] = {(w << 20) | (seq++ & 0xFFFFF), nn};
            ++nn;
            std::push_heap(heap, heap + hn, cmp);
        }
        int maxd = 0, sn = 0;
        st[sn++] = {heap[0].second, 0};
        while (sn > 0)
        {
            auto [ni, d] = st[--sn];
            const Node &nd = nodes[ni];
            if (nd.left < 0)
            {
                int s = -1 - nd.left;
                len[s] = (uint8_t)std::min(d, 255);
                maxd = std::max(maxd, d);
            }
            else
            {
                st[sn++] = {nd.left, d + 1};
                st[sn++] = {nd.right, d + 1};
            }
        }
        if (maxd <= maxbits)
            return;
        for (int s = 0; s < nsym; ++s)
            if (f[s])
                f[s] = (f[s] + 1) / 2;
    }
}

static void canon(const uint8_t *len, int n, uint16_t *code)
{
    uint16_t blc[16] = {0}, next[16] = {0};
    for (int i = 0; i < n; ++i)
        blc[len[i]]++;
    blc[0] = 0;
    uint16_t c = 0;
    for (int b = 1; b < 16; ++b)
    {
        c = (uint16_t)((c + blc[b - 1]) << 1);
        next[b] = c;
    }
    for (int i = 0; i < n; ++i)
    {
        if (!len[i])
        {
            code[i] = 0;
            continue;
        }
        uint16_t v = next[len[i]]++;
        uint16_t r = 0;
        for (int k = 0; k < len[i]; ++k)
        {
            r = (uint16_t)((r << 1) | (v & 1));
            v >>= 1;
        }
        code[i] = r;
    }
}

struct Sym
{
    uint16_t lit;
    uint16_t dist;
};

static int len_index(int l)
{
    int i = 28;
    while (LBASE[i] > l)
        --i;
    return i;
}
static int dist_index(int d)
{
    int i = 29;
    while (DBASE[i] > d)
        --i;
    return i;
}

static void force_two(uint32_t *f, int n)
{
    int used = 0;
    for (int i = 0; i < n; ++i)
        if (f[i])
            ++used;
    for (int i = 0; i < n && used < 2; ++i)
        if (!f[i])
        {
            f[i] = 1;
            ++used;
        }
}

static void emit_block(BitW &w, const std::vector<Sym> &syms, size_t s0, size_t s1, std::string_view raw, bool final)
{
    uint32_t lf[286] = {0}, df[30] = {0};
    for (size_t i = s0; i < s1; ++i)
    {
        const Sym &s = syms[i];
        if (!s.dist)
            lf[s.lit]++;
        else
        {
            lf[257 + len_index(s.lit)]++;
            df[dist_index(s.dist)]++;
        }
    }
    lf[256]++;
    uint64_t extra = 0;
    for (size_t i = s0; i < s1; ++i)
        if (syms[i].dist)
            extra += LEXT[len_index(syms[i].lit)] + DEXT[dist_index(syms[i].dist)];
    uint32_t lfd[286], dfd[30];
    std::memcpy(lfd, lf, sizeof(lf));
    std::memcpy(dfd, df, sizeof(df));
    force_two(lfd, 286);
    force_two(dfd, 30);
    uint8_t ll[286], dl[30];
    build_lengths(lfd, 286, 15, ll);
    build_lengths(dfd, 30, 15, dl);
    int hlit = 286;
    while (hlit > 257 && !ll[hlit - 1])
        --hlit;
    int hdist = 30;
    while (hdist > 1 && !dl[hdist - 1])
        --hdist;
    uint8_t seq[316];
    size_t seqn = 0;
    std::memcpy(seq, ll, (size_t)hlit);
    seqn = (size_t)hlit;
    std::memcpy(seq + seqn, dl, (size_t)hdist);
    seqn += (size_t)hdist;
    std::pair<uint8_t, uint8_t> rle[316];
    size_t rlen = 0;
    for (size_t i = 0; i < seqn;)
    {
        uint8_t v = seq[i];
        size_t j = i;
        while (j < seqn && seq[j] == v)
            ++j;
        size_t run = j - i;
        if (v == 0)
        {
            while (run >= 11)
            {
                size_t k = std::min<size_t>(run, 138);
                rle[rlen++] = {uint8_t{18}, (uint8_t)(k - 11)};
                run -= k;
            }
            if (run >= 3)
            {
                rle[rlen++] = {uint8_t{17}, (uint8_t)(run - 3)};
                run = 0;
            }
            while (run--)
                rle[rlen++] = {uint8_t{0}, uint8_t{0}};
        }
        else
        {
            rle[rlen++] = {v, uint8_t{0}};
            --run;
            while (run >= 3)
            {
                size_t k = std::min<size_t>(run, 6);
                rle[rlen++] = {uint8_t{16}, (uint8_t)(k - 3)};
                run -= k;
            }
            while (run--)
                rle[rlen++] = {v, uint8_t{0}};
        }
        i = j;
    }
    uint32_t cf[19] = {0};
    for (size_t ri = 0; ri < rlen; ++ri)
        cf[rle[ri].first]++;
    force_two(cf, 19);
    uint8_t cl[19];
    build_lengths(cf, 19, 7, cl);
    int hclen = 19;
    while (hclen > 4 && !cl[CLORD[hclen - 1]])
        --hclen;
    uint64_t dyn = 3 + 5 + 5 + 4 + 3ull * (uint64_t)hclen;
    for (size_t ri = 0; ri < rlen; ++ri)
    {
        const auto &r = rle[ri];
        dyn += cl[r.first] + (r.first == 16 ? 2 : r.first == 17 ? 3 : r.first == 18 ? 7 : 0);
    }
    for (int i = 0; i < 286; ++i)
        dyn += (uint64_t)lf[i] * ll[i];
    for (int i = 0; i < 30; ++i)
        dyn += (uint64_t)df[i] * dl[i];
    dyn += extra;
    uint8_t fl[288], fdl[30];
    for (int i = 0; i < 288; ++i)
        fl[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    for (int i = 0; i < 30; ++i)
        fdl[i] = 5;
    uint64_t fix = 3;
    for (int i = 0; i < 286; ++i)
        fix += (uint64_t)lf[i] * fl[i];
    for (int i = 0; i < 30; ++i)
        fix += (uint64_t)df[i] * fdl[i];
    fix += extra;
    uint64_t nst = (raw.size() + 65534) / 65535;
    if (!nst)
        nst = 1;
    uint64_t sto = nst * (3 + 7 + 32) + 8ull * raw.size();
    if (sto < dyn && sto < fix)
    {
        size_t off = 0;
        do
        {
            size_t k = std::min<size_t>(raw.size() - off, 65535);
            bool last = final && off + k == raw.size();
            w.put(last ? 1 : 0, 1);
            w.put(0, 2);
            w.align();
            w.put((uint32_t)k, 16);
            w.put((uint32_t)(~k & 0xFFFF), 16);
            for (size_t i = 0; i < k; ++i)
                w.put((unsigned char)raw[off + i], 8);
            off += k;
        } while (off < raw.size());
        return;
    }
    const uint8_t *L;
    const uint8_t *D;
    uint16_t lc[288], dc[30];
    w.put(final ? 1 : 0, 1);
    if (fix <= dyn)
    {
        w.put(1, 2);
        canon(fl, 288, lc);
        canon(fdl, 30, dc);
        L = fl;
        D = fdl;
    }
    else
    {
        w.put(2, 2);
        w.put((uint32_t)(hlit - 257), 5);
        w.put((uint32_t)(hdist - 1), 5);
        w.put((uint32_t)(hclen - 4), 4);
        for (int i = 0; i < hclen; ++i)
            w.put(cl[CLORD[i]], 3);
        uint16_t cc[19];
        canon(cl, 19, cc);
        for (size_t ri = 0; ri < rlen; ++ri)
        {
            const auto &r = rle[ri];
            w.put(cc[r.first], cl[r.first]);
            if (r.first == 16)
                w.put(r.second, 2);
            else if (r.first == 17)
                w.put(r.second, 3);
            else if (r.first == 18)
                w.put(r.second, 7);
        }
        canon(ll, 286, lc);
        canon(dl, 30, dc);
        L = ll;
        D = dl;
    }
    for (size_t i = s0; i < s1; ++i)
    {
        const Sym &s = syms[i];
        if (!s.dist)
        {
            w.put(lc[s.lit], L[s.lit]);
            continue;
        }
        int li = len_index(s.lit);
        w.put(lc[257 + li], L[257 + li]);
        w.put((uint32_t)(s.lit - LBASE[li]), LEXT[li]);
        int di = dist_index(s.dist);
        w.put(dc[di], D[di]);
        w.put((uint32_t)(s.dist - DBASE[di]), DEXT[di]);
    }
    w.put(lc[256], L[256]);
}

static void compress_into(std::string_view data, int level, std::string &out)
{
    const size_t n = data.size();
    const uint8_t *d = reinterpret_cast<const uint8_t *>(data.data());
    if (n < 80)
    {
        // RFC-1950 stored block (BTYPE=00): zero hash-table / Huffman cost on tiny datagrams.
        out.reserve(out.size() + 2 + 5 + n + 4);
        out.push_back((char)0x78);
        out.push_back((char)(uint8_t)0x9C);
        out.push_back((char)0x01); // BFINAL=1, BTYPE=00
        const uint16_t len = (uint16_t)n;
        const uint16_t nlen = (uint16_t)(len ^ 0xFFFFu);
        out.push_back((char)(len & 0xFFu));
        out.push_back((char)((len >> 8) & 0xFFu));
        out.push_back((char)(nlen & 0xFFu));
        out.push_back((char)((nlen >> 8) & 0xFFu));
        if (n > 0)
            out.append(data.substr(0, n));
        const uint32_t ad = adler32(data);
        out.push_back((char)(ad >> 24));
        out.push_back((char)(ad >> 16));
        out.push_back((char)(ad >> 8));
        out.push_back((char)ad);
        return;
    }
    const bool fast = level <= 2;
    const int MAX_CHAIN = fast ? 16 : 128;
    const int GOOD = fast ? 4 : 8;
    const int NICE = fast ? 32 : 128;
    const int LAZY = fast ? 0 : 16;
    const size_t WSIZE = 32768;
    const int HBITS = 15;
    struct ZScratch
    {
        std::array<int32_t, (size_t)1 << 15> head;
        std::vector<uint16_t> touched;
        std::vector<int32_t> prev;
        std::vector<Sym> syms;
        std::vector<size_t> sympos;
        ZScratch()
        {
            head.fill(-1);
        }
    };
    thread_local ZScratch zs;
    auto &head = zs.head;
    auto &touched = zs.touched;
    auto &prev = zs.prev;
    auto &syms = zs.syms;
    auto &sympos = zs.sympos;
    touched.clear();
    if (prev.size() < (n ? n : 1))
        prev.resize(n ? n : 1);
    syms.clear();
    sympos.clear();
    if (syms.capacity() < n / 2 + 16)
        syms.reserve(n / 2 + 16);
    if (sympos.capacity() < n / 2 + 16)
        sympos.reserve(n / 2 + 16);
    auto hash = [&](size_t i) {
        return (uint32_t)(((d[i] << 10) ^ (d[i + 1] << 5) ^ d[i + 2]) * 2654435761u) >> (32 - HBITS);
    };
    auto insert = [&](size_t i) {
        if (i + 2 >= n)
            return;
        uint32_t h = hash(i);
        if (head[h] == -1)
            touched.push_back((uint16_t)h);
        prev[i] = head[h];
        head[h] = (int32_t)i;
    };
    auto longest = [&](size_t i, int prev_len, int &best_dist) {
        int best = 0;
        best_dist = 0;
        if (i + 2 >= n)
            return 0;
        int maxlen = (int)std::min<size_t>(258, n - i);
        int chain = MAX_CHAIN;
        if (prev_len >= GOOD)
            chain >>= 2;
        int32_t c = prev[i];
        while (c >= 0 && i - (size_t)c <= WSIZE && chain-- > 0)
        {
            const uint8_t *a = d + i;
            const uint8_t *b = d + c;
            if (b[best] == a[best] && b[0] == a[0] && b[1] == a[1])
            {
                int l = 0;
                while (l < maxlen && a[l] == b[l])
                    ++l;
                if (l > best)
                {
                    best = l;
                    best_dist = (int)(i - (size_t)c);
                    if (l >= NICE || l >= maxlen)
                        break;
                }
            }
            c = prev[c];
        }
        if (best == 3 && best_dist > 4096)
            best = 0;
        if (best < 3)
            best = 0;
        return best;
    };
    size_t i = 0;
    if (fast)
    {
        while (i < n)
        {
            insert(i);
            int dist = 0;
            int len = longest(i, 0, dist);
            if (len >= 3)
            {
                syms.push_back({(uint16_t)len, (uint16_t)dist});
                sympos.push_back(i);
                size_t end = std::min(n, i + (size_t)len);
                for (size_t j = i + 1; j < end; ++j)
                    insert(j);
                i = end;
            }
            else
            {
                syms.push_back({d[i], 0});
                sympos.push_back(i);
                ++i;
            }
        }
    }
    else
    {
        bool have_prev = false;
        int prev_len = 0, prev_dist = 0;
        while (i < n)
        {
            insert(i);
            int len = 0, dist = 0;
            if (!have_prev || prev_len < LAZY)
                len = longest(i, have_prev ? prev_len : 0, dist);
            if (have_prev)
            {
                if (prev_len >= 3 && len <= prev_len)
                {
                    syms.push_back({(uint16_t)prev_len, (uint16_t)prev_dist});
                    sympos.push_back(i - 1);
                    size_t end = i - 1 + (size_t)prev_len;
                    for (size_t j = i + 1; j < end; ++j)
                        insert(j);
                    i = end;
                    have_prev = false;
                    continue;
                }
                syms.push_back({d[i - 1], 0});
                sympos.push_back(i - 1);
            }
            prev_len = len;
            prev_dist = dist;
            have_prev = true;
            ++i;
        }
        if (have_prev)
        {
            if (prev_len >= 3)
            {
                syms.push_back({(uint16_t)prev_len, (uint16_t)prev_dist});
                sympos.push_back(n - 1);
            }
            else
            {
                syms.push_back({d[n - 1], 0});
                sympos.push_back(n - 1);
            }
        }
    }
    for (uint16_t h : touched)
        head[h] = -1;
    touched.clear();
    out.reserve(out.size() + n / 3 + 64);
    out.push_back((char)0x78);
    out.push_back((char)(uint8_t)0x9C);
    BitW w{out};
    const size_t BLK = 16384;
    if (syms.empty())
        emit_block(w, syms, 0, 0, std::string_view(), true);
    for (size_t s0 = 0; s0 < syms.size(); s0 += BLK)
    {
        size_t s1 = std::min(syms.size(), s0 + BLK);
        size_t r0 = sympos[s0];
        size_t r1 = s1 < syms.size() ? sympos[s1] : n;
        emit_block(w, syms, s0, s1, data.substr(r0, r1 - r0), s1 == syms.size());
    }
    w.align();
    uint32_t ad = adler32(data);
    out.push_back((char)(ad >> 24));
    out.push_back((char)(ad >> 16));
    out.push_back((char)(ad >> 8));
    out.push_back((char)ad);
    if (prev.capacity() > 262144)
        std::vector<int32_t>().swap(prev);
    if (syms.capacity() > 131072)
        std::vector<Sym>().swap(syms);
    if (sympos.capacity() > 131072)
        std::vector<size_t>().swap(sympos);
    if (touched.capacity() > 65536)
        std::vector<uint16_t>().swap(touched);
}

std::string compress(std::string_view data, int level)
{
    std::string out;
    compress_into(data, level, out);
    return out;
}

#undef LBASE
#undef LEXT
#undef DBASE
#undef DEXT
#undef CLORD

bool decompress(std::string_view data, std::string &out, std::string *err, size_t max_out)
{
    constexpr size_t kReserveCap = 64 * 1024;
    const size_t guess = std::min(max_out, data.size() > (kReserveCap - 256) / 8 ? kReserveCap : data.size() * 8 + 256);
    if (!nola::zlib::inflate_zlib(data, out, err, max_out))
        return false;
    if (nola::diag::enabled() && out.size() > guess)
        nola::diag::note("P1|net|inflate|grow", "grow", p1_now(), [&] {
            return "net.diag act=inflate_grow out_b=" + std::to_string(out.size()) +
                   " guess_b=" + std::to_string(guess) + " in_b=" + std::to_string(data.size());
        });
    return true;
}
} // namespace z

namespace fs
{
bool read(const std::wstring &path, std::string &out)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz))
    {
        CloseHandle(h);
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    size_t got = 0;
    while (got < out.size())
    {
        DWORD r = 0;
        DWORD want = (DWORD)std::min<size_t>(out.size() - got, 1u << 30);
        if (!ReadFile(h, out.data() + got, want, &r, nullptr) || r == 0)
            break;
        got += r;
    }
    out.resize(got);
    CloseHandle(h);
    return true;
}
bool write(const std::wstring &path, std::string_view data)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    size_t put = 0;
    bool ok = true;
    while (put < data.size())
    {
        DWORD w = 0;
        DWORD want = (DWORD)std::min<size_t>(data.size() - put, 1u << 30);
        if (!WriteFile(h, data.data() + put, want, &w, nullptr) || w == 0)
        {
            ok = false;
            break;
        }
        put += w;
    }
    CloseHandle(h);
    return ok;
}
bool append(const std::wstring &path, std::string_view data)
{
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD w = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size();
    CloseHandle(h);
    return ok;
}
bool replace(const std::wstring &from, const std::wstring &to)
{
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
bool stat(const std::wstring &path, int64_t &mtime, uint64_t &size)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a))
        return false;
    mtime = ((int64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return true;
}
std::string text_mode(std::string_view s)
{
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s)
    {
        if (c == '\n')
            o.push_back('\r');
        o.push_back(c);
    }
    return o;
}
std::string universal_newlines(std::string_view s)
{
    if (s.find('\r') == std::string_view::npos)
        return std::string(s);
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        char c = s[i];
        if (c == '\r')
        {
            o.push_back('\n');
            if (i + 1 < s.size() && s[i + 1] == '\n')
                ++i;
        }
        else
            o.push_back(c);
    }
    return o;
}
} // namespace fs

static bool py_space(uint32_t cp)
{
    return (cp >= 0x09 && cp <= 0x0D) || (cp >= 0x1C && cp <= 0x20) || cp == 0x85 || cp == 0xA0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
           cp == 0x3000;
}

std::string py_strip(const std::string &s)
{
    size_t b = 0, e = s.size();
    while (b < e)
    {
        size_t i = b;
        uint32_t cp = js::get_cp(s, i);
        if (!py_space(cp))
            break;
        b = i;
    }
    while (e > b)
    {
        size_t st = e - 1;
        while (st > b && ((uint8_t)s[st] & 0xC0) == 0x80)
            --st;
        size_t i = st;
        uint32_t cp = js::get_cp(s, i);
        if (!py_space(cp))
            break;
        e = st;
    }
    return s.substr(b, e - b);
}

bool read_text_strip(const std::wstring &path, std::string &out, bool &decode_error)
{
    decode_error = false;
    std::string raw;
    if (!fs::read(path, raw))
        return false;
    if (!js::utf8_valid(raw))
    {
        decode_error = true;
        return true;
    }
    out = py_strip(fs::universal_newlines(raw));
    return true;
}

bool ascii_digits(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (c < '0' || c > '9')
            return false;
    return true;
}

bool py_int(const js::V &v, int64_t &out)
{
    using js::V;
    if (v.t == V::boolean)
    {
        out = v.b ? 1 : 0;
        return true;
    }
    if (v.t == V::integer)
    {
        auto r = std::from_chars(v.s.data(), v.s.data() + v.s.size(), out);
        return r.ec == std::errc();
    }
    if (v.t == V::real)
    {
        if (!std::isfinite(v.d) || std::fabs(v.d) > 9.2e18)
            return false;
        out = (int64_t)v.d;
        return true;
    }
    if (v.t == V::string)
    {
        std::string s = py_strip(v.s);
        std::string t;
        for (char c : s)
            if (c != '_')
                t.push_back(c);
        size_t k = 0;
        if (!t.empty() && (t[0] == '+' || t[0] == '-'))
            k = 1;
        if (k >= t.size())
            return false;
        for (size_t i = k; i < t.size(); ++i)
            if (t[i] < '0' || t[i] > '9')
                return false;
        auto r = std::from_chars(t.data() + (t[0] == '+' ? 1 : 0), t.data() + t.size(), out);
        return r.ec == std::errc();
    }
    return false;
}

namespace proto
{
using js::V;

std::atomic<uint64_t> g_zInBytes{0}, g_zOutBytes{0}, g_zUs{0};

std::string pack(uint8_t typ, const V &obj)
{
    thread_local std::string tl_body;
    tl_body.clear();
    js::dump(obj, tl_body, true);
    std::string d;
    d.reserve(4 + tl_body.size() / 2 + 32);
    d.append("S2", 2);
    d.push_back((char)PROTO);
    d.push_back((char)typ);
    double t0 = clock_s();
    z::compress_into(tl_body, 2, d);
    double dt = clock_s() - t0;
    g_zInBytes.fetch_add(tl_body.size(), std::memory_order_relaxed);
    g_zOutBytes.fetch_add(d.size() >= 4 ? d.size() - 4 : 0, std::memory_order_relaxed);
    if (dt > 0)
        g_zUs.fetch_add((uint64_t)(dt * 1e6), std::memory_order_relaxed);
    if (tl_body.capacity() > 262144)
        std::string().swap(tl_body);
    return d;
}

Unpack unpack(std::string_view data, uint8_t &typ, V &obj, std::string &err)
{
    if (!data.empty() && data[0] == '{')
    {
        err = "peer relay speaks protocol v1 (plain JSON datagram): update the other PC's relay and main.lua";
        return Unpack::v1;
    }
    if (data.size() < 5 || data[0] != 'S' || data[1] != '2')
    {
        err = fmt("unknown datagram (%d bytes)", (int)data.size());
        return Unpack::unknown;
    }
    if ((uint8_t)data[2] != PROTO)
    {
        err = fmt("peer relay speaks protocol v%d, this relay v%d", (int)(uint8_t)data[2], PROTO);
        return Unpack::version;
    }
    typ = (uint8_t)data[3];
    thread_local std::string tl_raw;
    tl_raw.clear();
    std::string zerr;
    const std::string_view body(data.data() + 4, data.size() - 4);
    constexpr size_t kUdpInflateMax = (size_t)2 << 20;
    if (!z::decompress(body, tl_raw, &zerr, kUdpInflateMax))
    {
        if (tl_raw.capacity() > 262144)
            std::string().swap(tl_raw);
        if (nola::diag::enabled())
            nola::diag::note("P1|net|inflate|fail", "fail", p1_now(), [&] {
                return "net.diag act=inflate_fail err=" + lf_quote(zerr) + " wire_b=" + std::to_string(data.size());
            });
        err = "error('Error -3 while decompressing data: " + zerr + "')";
        return Unpack::corrupt;
    }
    std::string jerr;
    if (!js::utf8_valid(tl_raw))
    {
        if (tl_raw.capacity() > 262144)
            std::string().swap(tl_raw);
        err = "UnicodeDecodeError('utf-8')";
        return Unpack::corrupt;
    }
    bool ok = js::parse_checked(tl_raw, obj, &jerr);
    if (tl_raw.capacity() > 262144)
        std::string().swap(tl_raw);
    if (!ok)
    {
        err = "JSONDecodeError('" + jerr + "')";
        return Unpack::corrupt;
    }
    return Unpack::ok;
}

void AppCache::put(const std::string &key, V v)
{
    packed.erase(key);
    auto it = map.find(key);
    if (it != map.end())
    {
        it->second = std::move(v);
        return;
    }
    map.emplace(key, std::move(v));
    order.push_back(key);
}

const V &get_or_null(const V &o, std::string_view k)
{
    static const V nil;
    const V *p = o.get(k);
    return p ? *p : nil;
}

const V &get_or_zero(const V &o, std::string_view k)
{
    static const V zero = V::Int(0);
    const V *p = o.get(k);
    return p ? *p : zero;
}

std::vector<std::pair<std::string, size_t>> x1_tag_sizes(std::string_view x1)
{
    std::vector<std::pair<std::string, size_t>> out;
    size_t i = 0;
    while ((i = x1.find('#', i)) != std::string_view::npos)
    {
        size_t j = i + 1;
        while (j < x1.size() && ((x1[j] >= 'A' && x1[j] <= 'Z') || (x1[j] >= '0' && x1[j] <= '9')))
            ++j;
        if (j == i + 1 || j >= x1.size() || x1[j] != ':' || x1[i + 1] < 'A' || x1[i + 1] > 'Z')
        {
            i = j;
            continue;
        }
        size_t b = j + 1;
        size_t e = b;
        while (e < x1.size())
        {
            size_t h = x1.find('#', e);
            if (h == std::string_view::npos)
            {
                e = x1.size();
                break;
            }
            size_t k = h + 1;
            while (k < x1.size() && ((x1[k] >= 'A' && x1[k] <= 'Z') || (x1[k] >= '0' && x1[k] <= '9')))
                ++k;
            if (k > h + 1 && k < x1.size() && x1[k] == ':' && x1[h + 1] >= 'A' && x1[h + 1] <= 'Z')
            {
                e = h;
                break;
            }
            e = h + 1;
        }
        out.push_back({std::string(x1.substr(i + 1, j - i - 1)), e - b});
        i = e;
    }
    return out;
}

bool frag_split(std::string_view dg, uint32_t msg_id, std::vector<std::string> &out)
{
    out.clear();
    if (dg.empty())
        return false;
    size_t total = (dg.size() + FRAG_SLICE - 1) / FRAG_SLICE;
    if (total == 0 || total > FRAG_MAX_PARTS)
        return false;
    out.reserve(total);
    for (size_t i = 0; i < total; ++i)
    {
        size_t off = i * FRAG_SLICE;
        size_t len = std::min(FRAG_SLICE, dg.size() - off);
        std::string f;
        f.reserve(FRAG_HDR + len);
        f.append("S2", 2);
        f.push_back((char)PROTO);
        f.push_back((char)T_FRAG);
        f.push_back((char)(msg_id & 0xFFu));
        f.push_back((char)((msg_id >> 8) & 0xFFu));
        f.push_back((char)((msg_id >> 16) & 0xFFu));
        f.push_back((char)((msg_id >> 24) & 0xFFu));
        f.push_back((char)(uint8_t)i);
        f.push_back((char)(uint8_t)total);
        f.append(dg.data() + off, len);
        out.push_back(std::move(f));
    }
    return true;
}

void FragRing::evict_expired(double now)
{
    for (auto &s : slots)
    {
        if (s.used && now - s.last_at > FRAG_TTL)
        {
            s.used = false;
            s.parts.clear();
            ++rx_drop;
        }
    }
}

uint64_t FragRing::clear_incomplete()
{
    uint64_t dropped = 0;
    for (auto &s : slots)
    {
        if (s.used)
        {
            s.used = false;
            s.parts.clear();
            ++rx_drop;
            ++dropped;
        }
    }
    return dropped;
}

void FragRing::reset()
{
    for (auto &s : slots)
        s = Slot{};
    rx_ok = 0;
    rx_drop = 0;
    rx_bad = 0;
}

int FragRing::feed(std::string_view dg, double now, std::string &out)
{
    if (dg.size() <= FRAG_HDR || dg[0] != 'S' || dg[1] != '2' || (uint8_t)dg[2] != PROTO || (uint8_t)dg[3] != T_FRAG)
    {
        ++rx_bad;
        return -1;
    }
    uint32_t msg_id = (uint32_t)(uint8_t)dg[4] | ((uint32_t)(uint8_t)dg[5] << 8) | ((uint32_t)(uint8_t)dg[6] << 16) |
                      ((uint32_t)(uint8_t)dg[7] << 24);
    uint8_t idx = (uint8_t)dg[8];
    uint8_t total = (uint8_t)dg[9];
    size_t slice_len = dg.size() - FRAG_HDR;
    if (total == 0 || total > FRAG_MAX_PARTS || idx >= total || slice_len == 0 || slice_len > FRAG_SLICE_RX_MAX)
    {
        ++rx_bad;
        return -1;
    }
    evict_expired(now);
    Slot *target = nullptr;
    for (auto &s : slots)
    {
        if (s.used && s.msg_id == msg_id)
        {
            if (s.total != total)
            {
                ++rx_bad;
                return -1;
            }
            target = &s;
            break;
        }
    }
    if (!target)
    {
        for (auto &s : slots)
        {
            if (!s.used)
            {
                target = &s;
                break;
            }
        }
        if (!target)
        {
            target = &slots[0];
            for (auto &s : slots)
                if (s.last_at < target->last_at)
                    target = &s;
            ++rx_drop;
        }
        target->used = true;
        target->msg_id = msg_id;
        target->total = total;
        target->got_mask = 0;
        target->last_at = now;
        target->parts.assign(total, std::string());
    }
    target->last_at = now;
    uint64_t bit = uint64_t{1} << idx;
    if (!(target->got_mask & bit))
    {
        target->parts[idx].assign(dg.data() + FRAG_HDR, slice_len);
        target->got_mask |= bit;
    }
    uint64_t full_mask = (total == 64) ? ~uint64_t{0} : ((uint64_t{1} << total) - 1);
    if (target->got_mask == full_mask)
    {
        size_t total_sz = 0;
        for (const auto &p : target->parts)
            total_sz += p.size();
        out.clear();
        out.reserve(total_sz);
        for (const auto &p : target->parts)
            out.append(p);
        target->used = false;
        target->parts.clear();
        ++rx_ok;
        return 1;
    }
    return 0;
}

// Split and, while any header is above the diagnostic threshold, drop
// optional/diagnostic x1 tags in the frozen priority order on the parsed
// x1/vx1 strings (never mutating raw JSON text).
inline bool headers_over(const std::vector<std::string> &hdrs, const std::vector<bool> *no_budget = nullptr)
{
    for (size_t i = 0; i < hdrs.size(); ++i)
    {
        if (no_budget && i < no_budget->size() && (*no_budget)[i])
            continue;
        if (hdrs[i].size() > MTU_SAFE)
            return true;
    }
    return false;
}

Sender::Err split_budget(Sender &snd, std::string_view txt, double now, const std::vector<const AppCache *> &hv,
                         std::vector<std::string> &common, std::vector<std::string> &hdrs, std::string &msg,
                         int &dropped, bool utf8_checked, const std::vector<bool> *no_budget,
                         const std::vector<bool> *bin_views,
                         std::vector<std::pair<std::string, std::string>> *nn_nl_out, bool netbin_cap,
                         const std::vector<std::string> *x1_append, const std::vector<bool> *lane_views,
                         const std::unordered_map<std::string, uint8_t> *tag_lanes,
                         std::vector<std::vector<std::pair<std::string, std::string>>> *p1_tags_out,
                         std::vector<std::vector<std::pair<std::string, std::string>>> *p2_tags_out,
                         const std::vector<std::pair<uint32_t, uint32_t>> *ack_seqs, bool *p0_only_out)
{
    dropped = 0;
    return snd.split_n(txt, now, hv, common, hdrs, msg, nullptr, &dropped, utf8_checked, no_budget, bin_views,
                       nn_nl_out, netbin_cap, x1_append, lane_views, tag_lanes, p1_tags_out, p2_tags_out, ack_seqs,
                       p0_only_out);
}

static uint8_t default_tag_lane(std::string_view tag)
{
    if (tag == "H" || tag == "CK" || tag == "CR" || tag == "@W" || tag == "MV" || tag == "FH" || tag == "D" ||
        tag == "Dv" || tag == "ND" || tag == "L" || tag == "RV" || tag == "RVA" || tag == "GO" || tag == "WS" ||
        tag == "FF" || tag == "MD" || tag == "TH" || tag == "AN" || tag == "NA")
        return 0;
    if (tag == "C" || tag == "R" || tag == "Q" || tag == "YL" || tag == "X" || tag == "CL" || tag == "CO" ||
        tag == "CLT" || tag == "CLX" || tag == "S" || tag == "B" || tag == "NN" || tag == "NL" || tag == "IDS" ||
        tag == "EV" || tag == "EA" || tag == "VA" || tag == "VB" || tag == "MH" || tag == "HC" || tag == "NNV" ||
        tag == "QB" || tag == "QO")
        return 2;
    return 1;
}

static uint8_t lookup_tag_lane(std::string_view tag, const std::unordered_map<std::string, uint8_t> *tag_lanes)
{
    if (tag_lanes && !tag_lanes->empty())
    {
        auto it = tag_lanes->find(std::string(tag));
        if (it != tag_lanes->end() && it->second <= 2)
            return it->second;
    }
    return default_tag_lane(tag);
}

void split_x1_lanes(std::string_view x1, const std::unordered_map<std::string, uint8_t> *tag_lanes, std::string &p0_out,
                    std::vector<std::pair<std::string, std::string>> &p1_out,
                    std::vector<std::pair<std::string, std::string>> &p2_out)
{
    p0_out.clear();
    p1_out.clear();
    p2_out.clear();
    if (x1.empty())
        return;
    size_t i = 0;
    size_t first_tag = std::string_view::npos;
    auto find_next_tag = [&](size_t from, size_t &colon_out) -> size_t {
        size_t pos = from;
        while ((pos = x1.find('#', pos)) != std::string_view::npos)
        {
            size_t j = pos + 1;
            if (j < x1.size() && x1[j] >= 'A' && x1[j] <= 'Z')
            {
                while (j < x1.size() && ((x1[j] >= 'A' && x1[j] <= 'Z') || (x1[j] >= '0' && x1[j] <= '9')))
                    ++j;
                if (j > pos + 1 && j < x1.size() && x1[j] == ':')
                {
                    colon_out = j;
                    return pos;
                }
            }
            pos = pos + 1;
        }
        return std::string_view::npos;
    };
    size_t colon = 0;
    first_tag = find_next_tag(0, colon);
    if (first_tag == std::string_view::npos)
    {
        p0_out.assign(x1);
        return;
    }
    if (first_tag > 0)
        p0_out.append(x1.substr(0, first_tag));
    i = first_tag;
    while (i < x1.size())
    {
        size_t pay_b = colon + 1;
        size_t next_c = 0;
        size_t next_t = find_next_tag(pay_b, next_c);
        size_t pay_e = (next_t == std::string_view::npos) ? x1.size() : next_t;
        std::string_view tag = x1.substr(i + 1, colon - i - 1);
        std::string_view pay = x1.substr(pay_b, pay_e - pay_b);
        uint8_t lane = (tag == "H") ? 0 : lookup_tag_lane(tag, tag_lanes);
        if (lane == 0)
            p0_out.append(x1.substr(i, pay_e - i));
        else if (lane == 1)
            p1_out.emplace_back(std::string(tag), std::string(pay));
        else
            p2_out.emplace_back(std::string(tag), std::string(pay));
        if (next_t == std::string_view::npos)
            break;
        i = next_t;
        colon = next_c;
    }
}

std::string pack_x1_lane(uint8_t typ, uint32_t seq, std::string_view body)
{
    const bool zcomp = body.size() >= 256;
    std::string d;
    d.reserve(9 + (zcomp ? body.size() / 2 + 32 : body.size()));
    d.append("S2", 2);
    d.push_back((char)PROTO);
    d.push_back((char)typ);
    d.push_back((char)(seq & 0xFFu));
    d.push_back((char)((seq >> 8) & 0xFFu));
    d.push_back((char)((seq >> 16) & 0xFFu));
    d.push_back((char)((seq >> 24) & 0xFFu));
    d.push_back((char)(zcomp ? 1 : 0));
    if (zcomp)
    {
        double t0 = clock_s();
        z::compress_into(body, 2, d);
        double dt = clock_s() - t0;
        g_zInBytes.fetch_add(body.size(), std::memory_order_relaxed);
        g_zOutBytes.fetch_add(d.size() >= 9 ? d.size() - 9 : 0, std::memory_order_relaxed);
        if (dt > 0)
            g_zUs.fetch_add((uint64_t)(dt * 1e6), std::memory_order_relaxed);
    }
    else
    {
        d.append(body.data(), body.size());
    }
    return d;
}

bool unpack_x1_lane(std::string_view dg, uint8_t &typ, uint32_t &seq, std::string &body, std::string &err)
{
    body.clear();
    if (dg.size() < 9 || dg[0] != 'S' || dg[1] != '2' || (uint8_t)dg[2] != PROTO)
    {
        err = "bad_x1_lane_hdr";
        return false;
    }
    typ = (uint8_t)dg[3];
    if (typ != T_X1_P1 && typ != T_X1_P2)
    {
        err = "bad_x1_lane_typ";
        return false;
    }
    seq = (uint32_t)(uint8_t)dg[4] | ((uint32_t)(uint8_t)dg[5] << 8) | ((uint32_t)(uint8_t)dg[6] << 16) |
          ((uint32_t)(uint8_t)dg[7] << 24);
    const uint8_t flags = (uint8_t)dg[8];
    const std::string_view pay(dg.data() + 9, dg.size() - 9);
    if (flags & 1u)
    {
        std::string zerr;
        if (!z::decompress(pay, body, &zerr, (size_t)2 << 20))
        {
            err = "x1_lane_inflate(" + zerr + ")";
            return false;
        }
    }
    else
    {
        body.assign(pay.data(), pay.size());
    }
    if (!js::utf8_valid(body))
    {
        err = "UnicodeDecodeError('utf-8')";
        return false;
    }
    return true;
}

static bool is_hold_tag(std::string_view tag)
{
    return tag == "HC" || tag == "MH" || tag == "HM";
}

// Join, handshake, and save-transfer tags (lane 1 and 2 in data/mc_tags.tsv): their retransmits never wait on a
// loading peer or an active save transfer.
static bool is_bootstrap_tag(std::string_view tag)
{
    return tag == "HLD" || tag == "N" || tag == "JG" || tag == "HRJ" || tag == "HC" || tag == "HM" || tag == "VA" ||
           tag == "VB" || tag == "SS" || tag == "SC" || tag == "NM" || tag == "MH";
}

void LaneDeltaTx::reset()
{
    tx_seq = 0;
    peer_acked_seq = 0;
    slots.clear();
}

void LaneDeltaTx::on_ack(uint32_t ack_seq)
{
    if (ack_seq > peer_acked_seq)
        peer_acked_seq = ack_seq;
    for (auto it = slots.begin(); it != slots.end();)
    {
        if (it->second.val.empty() && peer_acked_seq >= it->second.changed_seq)
            it = slots.erase(it);
        else
            ++it;
    }
}

bool LaneDeltaTx::update_and_collect(const std::vector<std::pair<std::string, std::string>> &cur_tags, double now,
                                     double rtt_s, std::string &out_pkt, bool pause_retx)
{
    std::map<std::string, std::string> cur_map;
    for (const auto &kv : cur_tags)
        cur_map[kv.first] = kv.second;

    for (const auto &kv : cur_map)
    {
        auto it = slots.find(kv.first);
        if (it == slots.end())
        {
            if (kv.second.empty())
                continue;
            Slot sl;
            sl.val = kv.second;
            sl.changed_seq = tx_seq + 1;
            sl.last_tx_at = -1e9;
            sl.sent_once = false;
            sl.hold_until_ack = is_hold_tag(kv.first);
            slots.emplace(kv.first, std::move(sl));
        }
        else
        {
            Slot &sl = it->second;
            if (kv.second != sl.val)
            {
                if (kv.second.empty() && sl.hold_until_ack && peer_acked_seq < sl.changed_seq)
                    continue;
                sl.val = kv.second;
                sl.changed_seq = tx_seq + 1;
                sl.last_tx_at = -1e9;
                sl.sent_once = false;
            }
        }
    }

    for (auto &[tag, sl] : slots)
    {
        if (cur_map.count(tag))
            continue;
        if (!sl.val.empty())
        {
            if (sl.hold_until_ack && peer_acked_seq < sl.changed_seq)
                continue;
            sl.val.clear();
            sl.changed_seq = tx_seq + 1;
            sl.last_tx_at = -1e9;
            sl.sent_once = false;
        }
    }

    return poll_retransmit(now, rtt_s, out_pkt, pause_retx);
}

bool LaneDeltaTx::poll_retransmit(double now, double rtt_s, std::string &out_pkt, bool pause_retx)
{
    out_pkt.clear();
    if (slots.empty())
        return false;
    const double rto = std::max(0.100, 1.5 * rtt_s);
    std::vector<std::map<std::string, Slot>::iterator> unacked_its;
    bool any_due = false;
    for (auto it = slots.begin(); it != slots.end();)
    {
        Slot &sl = it->second;
        if (sl.val.empty() && peer_acked_seq >= sl.changed_seq)
        {
            it = slots.erase(it);
            continue;
        }
        if (sl.changed_seq > peer_acked_seq)
        {
            // Every unacked slot rides along and is renumbered, so a cumulative ack never skips one.
            // A paused lane gates only whether this poll is due: bootstrap tags and first sends.
            unacked_its.push_back(it);
            const bool eligible = !pause_retx || !sl.sent_once || is_bootstrap_tag(it->first);
            if (eligible && (!sl.sent_once || now - sl.last_tx_at >= rto))
                any_due = true;
        }
        ++it;
    }
    if (!any_due || unacked_its.empty())
        return false;

    ++tx_seq;
    if (tx_seq == 0)
        tx_seq = 1;
    std::string body;
    for (auto it : unacked_its)
    {
        body.push_back('#');
        body.append(it->first);
        body.push_back(':');
        body.append(it->second.val);
        it->second.changed_seq = tx_seq;
        it->second.sent_once = true;
        it->second.last_tx_at = now;
    }
    const uint8_t typ = (lane == 1) ? T_X1_P1 : T_X1_P2;
    out_pkt = pack_x1_lane(typ, tx_seq, body);
    return true;
}

Sender::Err Sender::split(std::string_view txt, double now, const AppCache &have, std::vector<std::string> &out,
                          std::string &msg)
{
    out.clear();
    std::vector<const AppCache *> hv{&have};
    std::vector<std::string> common, hdrs;
    Err e = split_n(txt, now, hv, common, hdrs, msg);
    if (e != Err::none)
        return e;
    out.reserve(common.size() + 1);
    out.push_back(std::move(hdrs[0]));
    for (auto &d : common)
        out.push_back(std::move(d));
    return Err::none;
}

Sender::Err Sender::split_n(std::string_view txt, double now, const std::vector<const AppCache *> &haves,
                            std::vector<std::string> &common, std::vector<std::string> &hdrs, std::string &msg,
                            const std::vector<std::string> *strip_tags, int *budget_dropped, bool utf8_checked,
                            const std::vector<bool> *no_budget, const std::vector<bool> *bin_views,
                            std::vector<std::pair<std::string, std::string>> *nn_nl_out, bool netbin_cap,
                            const std::vector<std::string> *x1_append, const std::vector<bool> *lane_views,
                            const std::unordered_map<std::string, uint8_t> *tag_lanes,
                            std::vector<std::vector<std::pair<std::string, std::string>>> *p1_tags_out,
                            std::vector<std::vector<std::pair<std::string, std::string>>> *p2_tags_out,
                            const std::vector<std::pair<uint32_t, uint32_t>> *ack_seqs, bool *p0_only_out)
{
    common.clear();
    common_lanes_.clear();
    hdrs.assign(haves.size(), std::string());
    if (nn_nl_out)
        nn_nl_out->assign(haves.size(), {});
    if (p1_tags_out)
        p1_tags_out->assign(haves.size(), {});
    if (p2_tags_out)
        p2_tags_out->assign(haves.size(), {});
    if (p0_only_out)
        *p0_only_out = false;
    V m;
    if (!(utf8_checked ? js::parse_checked(txt, m, nullptr) : js::parse(txt, m)))
        return Err::json;
    if (m.t != V::object)
    {
        msg = "local snapshot is not a JSON object";
        return Err::shape;
    }
    const V *ver = m.get("v");
    if (!ver || !js::py_eq(*ver, V::Int(PROTO)))
    {
        msg = fmt("local main.lua writes snapshot v=%s, this relay needs v=%d: update main.lua (or use the v1 relay)",
                  ver ? js::py_repr(*ver).c_str() : "None", PROTO);
        return Err::proto;
    }
    const V *p0v = m.get("p0_only");
    const bool p0_only = p0v && p0v->is_num() && p0v->num() != 0.0;
    if (p0_only_out)
        *p0_only_out = p0_only;
    m.pop("p0_only", nullptr);
    V npcs = V::Arr(), apps = V::Arr();
    m.pop("npcs", &npcs);
    m.pop("apps", &apps);
    V vx1;
    bool has_vx = m.pop("vx1", &vx1) && vx1.t == V::array;
    std::string ns;
    if (const V *nd = m.get("need"))
        ns = js::py_str(*nd);
    std::vector<std::string> need;
    {
        size_t s = 0;
        while (s <= ns.size())
        {
            size_t c = ns.find(',', s);
            if (c == std::string::npos)
                c = ns.size();
            if (c > s)
                need.emplace_back(ns.substr(s, c - s));
            s = c + 1;
        }
    }
    if (!p0_only)
        local_need_ = std::set<std::string>(need.begin(), need.end());
    if (npcs.t != V::array || apps.t != V::array)
    {
        msg = "local snapshot: npcs/apps are not lists";
        return Err::shape;
    }
    V ids = V::Arr();
    std::vector<std::string> keys;
    ids.a.reserve(npcs.a.size());
    keys.reserve(npcs.a.size());
    for (auto &n : npcs.a)
    {
        const V *id = n.t == V::object ? n.get("id") : nullptr;
        std::string k;
        if (!id || !js::key_of(*id, k))
        {
            msg = "local snapshot: npc without a usable id";
            return Err::shape;
        }
        ids.a.push_back(*id);
        keys.push_back(std::move(k));
    }
    std::vector<std::string> akeys;
    akeys.reserve(apps.a.size());
    for (auto &a : apps.a)
    {
        const V *h = a.t == V::object ? a.get("a") : nullptr;
        std::string k;
        if (!h || !js::key_of(*h, k))
        {
            msg = "local snapshot: app without a usable hash";
            return Err::shape;
        }
        akeys.push_back(std::move(k));
    }
    V sid = get_or_null(m, "sid");
    sid_ = js::py_str(sid);
    V f = get_or_null(m, "f");
    if (const V *vx_p = m.get("x"); vx_p && vx_p->is_num())
        host_x_ = vx_p->num();
    if (const V *vy_p = m.get("y"); vy_p && vy_p->is_num())
        host_y_ = vy_p->num();
    if (const V *vz_p = m.get("z"); vz_p && vz_p->is_num())
        host_z_ = vz_p->num();
    std::array<uint64_t, MAXV> cur_wseq{};
    for (size_t hi = 0; hi < haves.size() && hi < (size_t)MAXV; ++hi)
    {
        if (!haves[hi])
            continue;
        if (p0_only && !(lane_views && hi < lane_views->size() && (*lane_views)[hi]))
            continue;
        cur_wseq[hi] = ++hdr_wseq_[hi];
    }
    std::string orig_x1;
    if (const V *ox1 = m.get("x1"); ox1 && ox1->t == V::string)
        orig_x1 = ox1->s;
    std::vector<std::string> bin_x1(haves.size());
    std::vector<bool> has_bin_x1(haves.size(), false);
    if (!p0_only && bin_views)
    {
        for (size_t hi = 0; hi < haves.size(); ++hi)
        {
            if (!haves[hi] || hi >= bin_views->size() || !(*bin_views)[hi])
                continue;
            const std::string &src_x1 =
                (hi > 0 && has_vx && hi - 1 < vx1.a.size() && vx1.a[hi - 1].t == V::string) ? vx1.a[hi - 1].s : orig_x1;
            if (!src_x1.empty())
            {
                std::string stripped, nn_p, nl_p;
                if (bin::extract_nn_nl(src_x1, stripped, nn_p, nl_p))
                {
                    bin_x1[hi] = std::move(stripped);
                    has_bin_x1[hi] = true;
                    if (nn_nl_out && hi < nn_nl_out->size())
                    {
                        (*nn_nl_out)[hi].first = std::move(nn_p);
                        (*nn_nl_out)[hi].second = std::move(nl_p);
                    }
                }
            }
        }
    }
    m.set("ids", std::move(ids));
    m.set("frag", V::Int(netbin_cap ? 4 : 1));
    std::vector<std::string> present_tags;
    bool have_present = false;
    const bool iw = in_world();
    for (size_t hi = 0; hi < haves.size(); ++hi)
    {
        const AppCache *have = haves[hi];
        if (!have)
            continue;
        const bool use_lanes = lane_views && hi < lane_views->size() && (*lane_views)[hi];
        if (p0_only && !use_lanes)
            continue;
        std::string joined;
        bool first = true;
        for (auto &h : need)
        {
            if (have->has("s" + h))
                continue;
            if (!first)
                joined.push_back(',');
            joined += h;
            first = false;
        }
        // Mutate per-view fields in-place on `m` (zero V AST deep-copy across views).
        m.set("need", V::Str(std::move(joined)));
        if (iw)
            m.pop("iw", nullptr);
        else
            m.set("iw", V::Int(0));
        if (hi < (size_t)MAXV && cur_wseq[hi] > 0)
            m.set("ws", V::Int((int64_t)cur_wseq[hi]));
        else
            m.pop("ws", nullptr);
        if (iw && use_lanes && ack_seqs && hi < ack_seqs->size())
        {
            const uint32_t ap1 = (*ack_seqs)[hi].first;
            const uint32_t ap2 = (*ack_seqs)[hi].second;
            if (ap1 > 0)
                m.set("ap1", V::Int((int64_t)ap1));
            else
                m.pop("ap1", nullptr);
            if (ap2 > 0)
                m.set("ap2", V::Int((int64_t)ap2));
            else
                m.pop("ap2", nullptr);
        }
        else
        {
            m.pop("ap1", nullptr);
            m.pop("ap2", nullptr);
        }
        std::string x1v;
        if (has_bin_x1[hi])
            x1v = bin_x1[hi];
        else if (hi > 0 && has_vx && hi - 1 < vx1.a.size() && vx1.a[hi - 1].t == V::string)
            x1v = vx1.a[hi - 1].s;
        else
            x1v = orig_x1;
        if (!p0_only && x1_append && hi < x1_append->size() && !(*x1_append)[hi].empty())
            x1v += (*x1_append)[hi];
        if (use_lanes || p0_only)
        {
            std::string p0_x1;
            std::vector<std::pair<std::string, std::string>> p1_t, p2_t;
            split_x1_lanes(x1v, tag_lanes, p0_x1, p1_t, p2_t);
            x1v = std::move(p0_x1);
            if (!p0_only && use_lanes)
            {
                if (p1_tags_out && hi < p1_tags_out->size())
                    (*p1_tags_out)[hi] = std::move(p1_t);
                if (p2_tags_out && hi < p2_tags_out->size())
                    (*p2_tags_out)[hi] = std::move(p2_t);
            }
        }
        if (strip_tags && !strip_tags->empty() && !x1v.empty())
        {
            for (const std::string &stg : *strip_tags)
                x1v = s2r_budget::strip(x1v, stg);
        }
        m.set("x1", V::Str(x1v));
        hdrs[hi] = pack(T_HDR, m);
        const bool view_no_budget = no_budget && hi < no_budget->size() && (*no_budget)[hi];
        if (!p0_only && !use_lanes && budget_dropped && !view_no_budget && hdrs[hi].size() > MTU_SAFE && !x1v.empty())
        {
            if (!have_present)
            {
                present_tags = s2r_budget::present(txt);
                have_present = true;
            }
            for (const std::string &tag : present_tags)
            {
                std::string stripped = s2r_budget::strip(x1v, tag);
                if (stripped != x1v)
                {
                    x1v = std::move(stripped);
                    m.set("x1", V::Str(x1v));
                    hdrs[hi] = pack(T_HDR, m);
                    ++(*budget_dropped);
                    if (hdrs[hi].size() <= MTU_SAFE)
                        break;
                }
            }
        }
        size_t hx = (size_t)(hi < (size_t)MAXV ? hi : MAXV - 1);
        x1_len_[hx] = x1v.size();
        if (nola::diag::enabled())
        {
            auto &tags = x1_tags_[hx];
            for (auto &kv : x1_tag_sizes(x1v))
                tags[kv.first] = std::max(tags[kv.first], kv.second);
            nola::diag::note("P1|net|x1tags", "build", p1_now(), [&] {
                return "net.diag act=x1_tags view=" + std::to_string(hi) + " len_b=" + std::to_string(x1v.size()) +
                       " tags=" + std::to_string(tags.size());
            });
        }
    }
    if (p0_only)
        return Err::none;
    static const char *SIG[7] = {"x", "y", "z", "yaw", "a", "s", "wp"};
    for (size_t i = 0; i < npcs.a.size(); ++i)
    {
        V &n = npcs.a[i];
        std::array<V, 7> sig;
        for (size_t k = 0; k < 7; ++k)
            sig[k] = get_or_null(n, SIG[k]);
        auto it = npc_sent_.find(keys[i]);
        if (it != npc_sent_.end() && now - it->second.at < KEEPALIVE)
        {
            bool same = true;
            for (size_t k = 0; k < 7 && same; ++k)
                same = js::py_eq(it->second.sig[k], sig[k]);
            if (same)
                continue;
        }
        npc_sent_[keys[i]] = Sent{std::move(sig), now};
        V o = V::Object();
        o.set("sid", sid);
        o.set("f", f);
        o.set("n", std::move(n));
        common.push_back(pack(T_NPC, o));
        common_lanes_.push_back(bin::kLaneP2);
    }
    for (size_t i = 0; i < apps.a.size(); ++i)
    {
        auto it = app_sent_.find(akeys[i]);
        double last = it == app_sent_.end() ? -1e9 : it->second;
        if (now - last < APP_MIN_GAP)
            continue;
        app_sent_[akeys[i]] = now;
        common.push_back(pack(T_APP, apps.a[i]));
        common_lanes_.push_back(app_is_ql(apps.a[i]) ? bin::kLaneP2 : bin::kLaneP1);
    }
    for (auto it = npc_sent_.begin(); it != npc_sent_.end();)
    {
        if (now - it->second.at > 30)
            it = npc_sent_.erase(it);
        else
            ++it;
    }
    for (auto it = app_sent_.begin(); it != app_sent_.end();)
    {
        if (now - it->second > 30)
            it = app_sent_.erase(it);
        else
            ++it;
    }
    return Err::none;
}

void Assembler::reset_lanes()
{
    p0_x1_.clear();
    rx_seq_[0] = rx_seq_[1] = rx_seq_[2] = 0;
    rx_tags_[0].clear();
    rx_tags_[1].clear();
    rx_tags_[2].clear();
}

void Assembler::rebuild_merged_x1()
{
    if (!has_hdr_)
        return;
    std::string merged = p0_x1_;
    for (int lane = 1; lane <= 2; ++lane)
    {
        for (const auto &kv : rx_tags_[lane])
        {
            merged.push_back('#');
            merged.append(kv.first);
            merged.push_back(':');
            merged.append(kv.second);
        }
    }
    hdr_.set("x1", V::Str(std::move(merged)));
}

void RetiredSidRing::retire(std::string_view sid, double now)
{
    if (sid.empty())
        return;
    const uint64_t h = nola::hash::xxh64(sid.data(), sid.size());
    for (auto &s : slots)
    {
        if (s.used && s.hash == h)
        {
            s.at = now;
            return;
        }
    }
    size_t pick = 0;
    double oldest = slots[0].at;
    for (size_t i = 0; i < kCap; ++i)
    {
        if (!slots[i].used || (now - slots[i].at) >= kTtlS)
        {
            pick = i;
            break;
        }
        if (slots[i].at < oldest)
        {
            oldest = slots[i].at;
            pick = i;
        }
    }
    slots[pick] = Slot{h, now, true};
}

bool RetiredSidRing::is_retired(std::string_view sid, double now) const
{
    if (sid.empty())
        return false;
    const uint64_t h = nola::hash::xxh64(sid.data(), sid.size());
    for (const auto &s : slots)
    {
        if (s.used && s.hash == h && (now - s.at) < kTtlS)
            return true;
    }
    return false;
}

void RetiredSidRing::clear()
{
    for (auto &s : slots)
        s = Slot{};
}

void Assembler::retire_sid(std::string_view sid, double now)
{
    retired_sids_.retire(sid, now);
}

void Assembler::on_bye(std::string_view sid, double now)
{
    if (!sid.empty())
        retired_sids_.retire(sid, now);
    else if (has_hdr_)
    {
        if (const V *sv = hdr_.get("sid"); sv && sv->t == V::string && !sv->s.empty())
            retired_sids_.retire(sv->s, now);
    }
    has_hdr_ = false;
    hdr_ = V{};
    npcs_.clear();
    bin_dec_.reset();
    bin_str_.reset(0);
    bin_reset_pending_ = true;
    reset_lanes();
    has_ws_ = false;
    has_hdr_t_ = false;
    last_hdr_at_ = -1;
    last_iat_ms_ = 0;
    apply_iw(nullptr);
}

Assembler::Err Assembler::feed(std::string_view data, double now, std::string &msg, uint8_t *typ_out,
                               const RetiredSidRing *extra_retired)
{
    uint8_t btyp = 0;
    if (bin::is_bin_pkt(data, btyp))
    {
        if (typ_out)
            *typ_out = btyp;
        if (btyp == T_STR)
        {
            if (bin::is_str_request(data))
                return Err::none;
            const uint16_t prev_ep = bin_str_.epoch();
            if (!bin_str_.feed_defs(data))
            {
                msg = "corrupt T_STR";
                return Err::corrupt;
            }
            if (prev_ep != 0 && bin_str_.epoch() != prev_ep)
                bin_dec_.on_str_epoch_change();
            bin_dec_.resolve_pending(bin_str_);
            return Err::none;
        }
        if (btyp == T_NPCB)
        {
            if (!bin_dec_.feed(data, bin_str_, now))
            {
                msg = bin_dec_.last_reject() == bin::NpcBinDecoder::Reject::over_cap
                          ? "corrupt T_NPCB reason=over_cap"
                          : "corrupt T_NPCB reason=malformed";
                return Err::corrupt;
            }
            return Err::none;
        }
    }
    if (data.size() >= 9 && data[0] == 'S' && data[1] == '2' && (uint8_t)data[2] == PROTO &&
        ((uint8_t)data[3] == T_X1_P1 || (uint8_t)data[3] == T_X1_P2))
    {
        uint8_t ltyp = 0;
        uint32_t seq = 0;
        std::string body;
        if (!unpack_x1_lane(data, ltyp, seq, body, msg))
            return Err::corrupt;
        if (typ_out)
            *typ_out = ltyp;
        const int lane = (ltyp == T_X1_P1) ? 1 : 2;
        if (seq == 0 || seq <= rx_seq_[lane])
        {
            ++stale;
            return Err::none;
        }
        rx_seq_[lane] = seq;
        auto find_next_tag = [&](size_t from, size_t &colon_out) -> size_t {
            size_t pos = from;
            while ((pos = body.find('#', pos)) != std::string::npos)
            {
                size_t j = pos + 1;
                if (j < body.size() && body[j] >= 'A' && body[j] <= 'Z')
                {
                    while (j < body.size() &&
                           ((body[j] >= 'A' && body[j] <= 'Z') || (body[j] >= '0' && body[j] <= '9')))
                        ++j;
                    if (j > pos + 1 && j < body.size() && body[j] == ':')
                    {
                        colon_out = j;
                        return pos;
                    }
                }
                pos = pos + 1;
            }
            return std::string::npos;
        };
        size_t colon = 0;
        size_t ti = find_next_tag(0, colon);
        while (ti != std::string::npos)
        {
            size_t pay_b = colon + 1;
            size_t next_c = 0;
            size_t next_t = find_next_tag(pay_b, next_c);
            size_t pay_e = (next_t == std::string::npos) ? body.size() : next_t;
            std::string tag = body.substr(ti + 1, colon - ti - 1);
            std::string pay = body.substr(pay_b, pay_e - pay_b);
            if (pay.empty())
                rx_tags_[lane].erase(tag);
            else
                rx_tags_[lane][std::move(tag)] = std::move(pay);
            ti = next_t;
            colon = next_c;
        }
        if (has_hdr_)
        {
            rebuild_merged_x1();
            ++hdr_n;
        }
        return Err::none;
    }
    uint8_t typ = 0;
    V obj;
    Unpack u = unpack(data, typ, obj, msg);
    if (u == Unpack::v1 || u == Unpack::unknown || u == Unpack::version)
        return Err::proto;
    if (u == Unpack::corrupt)
        return Err::corrupt;
    if (typ_out)
        *typ_out = typ;
    if (typ == T_HDR)
    {
        if (obj.t != V::object)
        {
            msg = "AttributeError('header is not an object')";
            return Err::corrupt;
        }
        const V *sv = obj.get("sid");
        if (!sv || sv->t != V::string || sv->s.empty() || sv->s.size() > kMaxSidLen)
        {
            msg = "ValueError('invalid sid')";
            return Err::corrupt;
        }
        if (retired_sids_.is_retired(sv->s, now) || (extra_retired && extra_retired->is_retired(sv->s, now)))
        {
            ++stale;
            return Err::none;
        }
        if (has_hdr_)
        {
            bool same_sid = js::py_eq(get_or_null(hdr_, "sid"), get_or_null(obj, "sid"));
            if (same_sid && js::py_lt(get_or_zero(obj, "f"), get_or_zero(hdr_, "f")))
            {
                ++stale;
                return Err::none;
            }
            if (!same_sid)
            {
                npcs_.clear();
                bin_dec_.reset();
                bin_str_.reset(0);
                bin_reset_pending_ = true;
                reset_lanes();
                has_ws_ = false;
                has_hdr_t_ = false;
                last_hdr_at_ = -1;
                last_iat_ms_ = 0;
            }
            else
            {
                const V *tv = obj.get("t");
                const bool tOk = tv && tv->is_num();
                const double tSend = tOk ? tv->num() : 0.0;
                if (const V *wsv = obj.get("ws"); wsv && wsv->is_num())
                {
                    int64_t ws = (int64_t)wsv->num();
                    if (has_ws_ && ws > last_ws_ + 1)
                        hdr_lost += (uint64_t)(ws - last_ws_ - 1);
                    if (has_ws_ && ws == last_ws_ + 1 && has_hdr_t_ && tOk && tSend >= last_hdr_t_)
                    {
                        double txGap = (tSend - last_hdr_t_) * 1000.0;
                        if (txGap > hdr_tx_gap_max_ms)
                            hdr_tx_gap_max_ms = txGap;
                    }
                    if (!has_ws_ || ws > last_ws_)
                    {
                        last_ws_ = ws;
                        has_ws_ = true;
                        last_hdr_t_ = tSend;
                        has_hdr_t_ = tOk;
                    }
                }
                if (last_hdr_at_ > 0 && now >= last_hdr_at_)
                {
                    double iat = (now - last_hdr_at_) * 1000.0;
                    if (iat > hdr_iat_max_ms)
                        hdr_iat_max_ms = iat;
                    if (last_iat_ms_ > 0)
                    {
                        double d = std::fabs(iat - last_iat_ms_);
                        hdr_jitter_ms += (d - hdr_jitter_ms) / 16.0;
                    }
                    last_iat_ms_ = iat;
                }
            }
        }
        else
        {
            if (const V *wsv = obj.get("ws"); wsv && wsv->is_num())
            {
                const V *tv = obj.get("t");
                const bool tOk = tv && tv->is_num();
                last_ws_ = (int64_t)wsv->num();
                has_ws_ = true;
                last_hdr_t_ = tOk ? tv->num() : 0.0;
                has_hdr_t_ = tOk;
            }
        }
        last_hdr_at_ = now;
        int64_t frag_v = 0;
        if (const V *fv = obj.get("frag"))
            py_int(*fv, frag_v);
        hdr_ = std::move(obj);
        has_hdr_ = true;
        // iw=0 means the peer is loading; a header without the key is from an older peer and counts as in-world.
        apply_iw(hdr_.get("iw"));
        hdr_.pop("iw", nullptr);
        if (frag_v >= 4)
        {
            if (const V *xv = hdr_.get("x1"); xv && xv->t == V::string)
                p0_x1_ = xv->s;
            else
                p0_x1_.clear();
            rebuild_merged_x1();
        }
        else
        {
            reset_lanes();
        }
        ++hdr_n;
        ++hdr_win;
    }
    else if (typ == T_NPC)
    {
        const V *n = obj.t == V::object ? obj.get("n") : nullptr;
        if (!n)
        {
            msg = "KeyError('n')";
            return Err::corrupt;
        }
        const V *id = n->t == V::object ? n->get("id") : nullptr;
        std::string k;
        if (!id || !js::key_of(*id, k))
        {
            msg = "KeyError('id')";
            return Err::corrupt;
        }
        if (!has_hdr_)
        {
            ++stale;
            return Err::none;
        }
        const V *sv = obj.get("sid");
        const V *hsv = hdr_.get("sid");
        if (!sv || sv->t != V::string || sv->s.empty() || sv->s.size() > kMaxSidLen ||
            retired_sids_.is_retired(sv->s, now) || (extra_retired && extra_retired->is_retired(sv->s, now)) || !hsv ||
            hsv->t != V::string || sv->s != hsv->s)
        {
            ++stale;
            return Err::none;
        }
        auto it = npcs_.find(k);
        if (it != npcs_.end() && js::py_eq(it->second.sid, get_or_null(obj, "sid")) &&
            js::py_lt(get_or_zero(obj, "f"), it->second.f))
        {
            ++stale;
            return Err::none;
        }
        Npc rec{get_or_null(obj, "sid"), get_or_zero(obj, "f"), *n, now};
        npcs_[k] = std::move(rec);
    }
    else if (typ == T_APP)
    {
        const V *h = obj.t == V::object ? obj.get("a") : nullptr;
        std::string k;
        if (!h || !js::key_of(*h, k))
        {
            msg = "KeyError('a')";
            return Err::corrupt;
        }
        apps.put(k, std::move(obj));
        if (apps.map.size() > 512)
        {
            size_t drop = std::min<size_t>(64, apps.order.size());
            for (size_t i = 0; i < drop; ++i)
            {
                apps.map.erase(apps.order[i]);
                apps.packed.erase(apps.order[i]);
            }
            apps.order.erase(apps.order.begin(), apps.order.begin() + (ptrdiff_t)drop);
        }
    }
    else
    {
        msg = fmt("unknown datagram type %d", (int)typ);
        return Err::proto;
    }
    return Err::none;
}

static void dump_obj_dx(const V &obj, double dx, std::string &o)
{
    if (dx == 0 || obj.t != V::object)
    {
        js::dump(obj, o, false);
        return;
    }
    o.push_back('{');
    for (size_t i = 0; i < obj.o.size(); ++i)
    {
        if (i)
            o.append(", ", 2);
        js::dump_str(obj.o[i].first, o);
        o.append(": ", 2);
        if (obj.o[i].first == "x" && obj.o[i].second.is_num())
            js::dump(V::Real(obj.o[i].second.num() + dx), o, false);
        else
            js::dump(obj.o[i].second, o, false);
    }
    o.push_back('}');
}

std::string apply_bin_tags_to_json(const std::string &base_json, const RenderX1Slot &slot,
                                   const bin::BinDeltaBatch &batch)
{
    if (batch.empty() || slot.has_ascii_nn || slot.pos == std::string::npos || slot.pos > base_json.size())
        return base_json;
    std::string bin_nn, bin_nl;
    if (!batch.render(bin_nn, bin_nl) || (bin_nn.empty() && bin_nl.empty()))
        return base_json;
    std::string tags;
    tags.reserve(bin_nn.size() + bin_nl.size());
    tags.append(bin_nn);
    tags.append(bin_nl);
    std::string esc;
    esc.reserve(tags.size() + 16);
    js::dump_str(tags, esc);
    std::string out;
    out.reserve(base_json.size() + esc.size() + 16);
    out.append(base_json, 0, slot.pos);
    if (slot.has_x1)
    {
        if (esc.size() >= 2)
            out.append(esc, 1, esc.size() - 2);
    }
    else
    {
        if (slot.prefix_comma)
            out.append(", ", 2);
        out.append("\"x1\": ", 6);
        out.append(esc);
        if (!slot.prefix_comma && slot.pos + 1 < base_json.size())
            out.append(", ", 2);
    }
    out.append(base_json, slot.pos, std::string::npos);
    return out;
}

bool Assembler::render_with_bin(const std::set<std::string> &local_need, double now, double dx, std::string &out,
                                RenderX1Slot &slot, bin::BinDeltaBatch &bin_out, int pid)
{
    slot = RenderX1Slot{};
    bin_out.clear();
    if (!has_hdr_)
        return false;
    const V *ids_p = hdr_.get("ids");
    const size_t idn = (ids_p && ids_p->t == V::array) ? ids_p->a.size() : 0;
    std::vector<std::string> idk(idn);
    std::vector<uint8_t> idok(idn, 0);
    std::unordered_set<std::string_view> keep;
    keep.reserve(idn * 2 + 8);
    for (size_t i = 0; i < idn; ++i)
        if (js::key_of(ids_p->a[i], idk[i]))
        {
            idok[i] = 1;
            keep.insert(idk[i]);
        }
    for (auto it = npcs_.begin(); it != npcs_.end();)
    {
        double age = now - it->second.at;
        if ((!keep.count(it->first) && age > 2.0) || age > 30)
            it = npcs_.erase(it);
        else
            ++it;
    }
    const V &msid = get_or_null(hdr_, "sid");
    auto emit_apps = [&] {
        out.push_back('[');
        bool first = true;
        std::string k;
        for (auto &h : local_need)
        {
            k.clear();
            k.push_back('s');
            k += h;
            auto it = apps.map.find(k);
            if (it == apps.map.end())
                continue;
            if (!first)
                out.append(", ", 2);
            first = false;
            js::dump(it->second, out, false);
        }
        out.push_back(']');
    };
    auto emit_npcs = [&] {
        out.push_back('[');
        bool first = true;
        for (size_t i = 0; i < idn; ++i)
        {
            if (!idok[i])
                continue;
            auto it = npcs_.find(idk[i]);
            if (it == npcs_.end() || !js::py_eq(it->second.sid, msid) || now - it->second.at > NPC_STALE)
                continue;
            if (!first)
                out.append(", ", 2);
            first = false;
            dump_obj_dx(it->second.n, dx, out);
        }
        out.push_back(']');
    };
    out.clear();
    out.reserve(4096);
    out.push_back('{');
    bool first_kv = true;
    bool wrote_pid = false, wrote_apps = false, wrote_npcs = false, wrote_x1 = false;
    auto next_key = [&](const std::string &key) {
        if (!first_kv)
            out.append(", ", 2);
        first_kv = false;
        js::dump_str(key, out);
        out.append(": ", 2);
    };
    for (const auto &kv : hdr_.o)
    {
        if (kv.first == "ids" || kv.first == "frag" || kv.first == "ws" || kv.first == "ap1" || kv.first == "ap2" ||
            kv.first == "p0_only")
            continue;
        next_key(kv.first);
        if (pid >= 0 && kv.first == "pid")
        {
            out += std::to_string(pid);
            wrote_pid = true;
        }
        else if (kv.first == "apps")
        {
            emit_apps();
            wrote_apps = true;
        }
        else if (kv.first == "npcs")
        {
            emit_npcs();
            wrote_npcs = true;
        }
        else if (kv.first == "x1" && kv.second.t == V::string)
        {
            js::dump_str(kv.second.s, out);
            slot.has_x1 = true;
            slot.pos = out.size() - 1; // right before closing quote of "x1"
            slot.has_ascii_nn = (kv.second.s.find("#NN:") != std::string::npos);
            wrote_x1 = true;
        }
        else if (dx != 0 && kv.first == "x" && kv.second.is_num())
        {
            js::dump(V::Real(kv.second.num() + dx), out, false);
        }
        else
        {
            if (kv.first == "x1")
                wrote_x1 = true;
            js::dump(kv.second, out, false);
        }
    }
    if (!wrote_x1)
    {
        slot.has_x1 = false;
        slot.pos = out.size();
        slot.prefix_comma = !first_kv;
    }
    if (pid >= 0 && !wrote_pid)
    {
        next_key("pid");
        out += std::to_string(pid);
    }
    if (!wrote_apps)
    {
        next_key("apps");
        emit_apps();
    }
    if (!wrote_npcs)
    {
        next_key("npcs");
        emit_npcs();
    }
    out.push_back('}');

    const bool reset_pending = bin_reset_pending_;
    bin_reset_pending_ = false;
    if (bin_dec_.has_pending_render())
        bin_dec_.extract_batch(bin_out);
    if (slot.has_ascii_nn)
    {
        bin_out.clear();
        bin_out.reset_before = true;
    }
    else if (reset_pending)
    {
        bin_out.reset_before = true;
    }
    return true;
}

bool Assembler::render(const std::set<std::string> &local_need, double now, double dx, std::string &out, int pid)
{
    RenderX1Slot slot;
    bin::BinDeltaBatch bin_batch;
    std::string base;
    if (!render_with_bin(local_need, now, dx, base, slot, bin_batch, pid))
        return false;
    out = apply_bin_tags_to_json(base, slot, bin_batch);
    return true;
}

struct SxError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

SaveXfer::SaveXfer(std::wstring dir, Say say) : dir_(std::move(dir)), say_(std::move(say))
{
    std::string cur;
    bool bad = false;
    if (read_text_strip(p(L"sx_req.txt"), cur, bad) && DeleteFileW(p(L"sx_req.txt").c_str()))
        say_(fmt("net.sx act=stale_req_removed req=%s why=earlier_run", bad ? "?" : cur.c_str()));
}

SaveXfer::~SaveXfer()
{
    if (part_)
        std::fclose((std::FILE *)part_);
}

std::wstring SaveXfer::p(const wchar_t *name) const
{
    std::wstring d = dir_;
    if (!d.empty() && d.back() != L'\\' && d.back() != L'/')
        d.push_back(L'\\');
    return d + name;
}

bool is_hex_tok(std::string_view s)
{
    if (s.empty())
        return false;
    for (unsigned char ch : s)
    {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
            return false;
    }
    return true;
}

std::string lower_ascii(std::string_view s)
{
    std::string out(s);
    for (char &ch : out)
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch - 'A' + 'a');
    return out;
}

bool is_hex32(std::string_view s)
{
    return s.size() == 32 && is_hex_tok(s);
}

std::string sx_pkg_key(const std::string &wid, const std::string &base_hguid)
{
    return base_hguid.empty() ? wid : (wid + "|" + lower_ascii(base_hguid));
}

std::string sx_client_hash(const V &obj)
{
    const V *hv = obj.get("hash");
    if (!hv || hv->t != V::string || hv->s.size() > 16 || !is_hex_tok(hv->s))
        return {};
    return lower_ascii(hv->s);
}

std::string sx_hit_key(const std::string &wid, const std::string &client_hash)
{
    return client_hash.empty() ? std::string() : wid + "|h:" + client_hash;
}

bool sx_pkg_hit_hash(std::string_view pkg, std::string &hash_out)
{
    constexpr std::string_view kMagic = "S2SX1 ";
    const std::string_view head = pkg.substr(0, pkg.find('\n'));
    if (head.compare(0, kMagic.size(), kMagic) != 0 || head.find(" hit=1") == std::string_view::npos)
        return false;
    const size_t hp = head.find(" hash=");
    if (hp == std::string_view::npos)
        return false;
    const size_t s = hp + 6;
    const size_t e = head.find(' ', s);
    const std::string_view v = head.substr(s, e == std::string_view::npos ? std::string_view::npos : e - s);
    if (v.empty() || v.size() > 16 || !is_hex_tok(v))
        return false;
    hash_out = lower_ascii(v);
    return true;
}

std::string build_sx_req_line(const std::string &wid, const V &obj)
{
    std::string line = wid;
    const V *hv = obj.get("hash");
    const V *sv = obj.get("size");
    int64_t sz_val = 0;
    if (sv && sv->t == V::integer)
    {
        auto res = std::from_chars(sv->s.data(), sv->s.data() + sv->s.size(), sz_val, 10);
        if (res.ec != std::errc() || res.ptr != sv->s.data() + sv->s.size())
            sz_val = 0;
    }
    if (hv && hv->t == V::string && hv->s.size() <= 16 && is_hex_tok(hv->s) && sz_val > 0)
    {
        line += " hash=" + lower_ascii(hv->s) + " size=" + std::to_string(sz_val);
        const V *shv = obj.get("sha256");
        if (shv && shv->t == V::string && shv->s.size() == 64 && is_hex_tok(shv->s))
            line += " sha256=" + lower_ascii(shv->s);
    }
    if (const V *bhv = obj.get("base_hguid"); bhv && bhv->t == V::string && is_hex32(bhv->s))
        line += " base_hguid=" + lower_ascii(bhv->s);
    return line;
}

static bool read_wp_cache_meta(const std::wstring &txt_path, const std::wstring &sav_path, std::string &out_hash,
                               int64_t &out_size, std::string &out_sha256)
{
    out_hash.clear();
    out_size = 0;
    out_sha256.clear();
    int64_t mt = 0;
    uint64_t sav_sz = 0;
    if (!fs::stat(sav_path, mt, sav_sz) || sav_sz == 0)
        return false;
    std::string hdr;
    if (!fs::read(txt_path, hdr))
        return false;
    size_t nl = hdr.find('\n');
    if (nl != std::string::npos)
        hdr.resize(nl);
    if (!hdr.empty() && hdr.back() == '\r')
        hdr.pop_back();
    static constexpr std::string_view kMagic = "#S2WPC 1 ";
    if (hdr.size() < kMagic.size() || hdr.compare(0, kMagic.size(), kMagic) != 0)
        return false;
    std::string hash_tok, sha_tok;
    int64_t size_val = 0;
    size_t i = kMagic.size();
    while (i < hdr.size())
    {
        while (i < hdr.size() && (hdr[i] == ' ' || hdr[i] == '\t'))
            ++i;
        size_t s = i;
        while (i < hdr.size() && hdr[i] != ' ' && hdr[i] != '\t')
            ++i;
        std::string_view kv(hdr.data() + s, i - s);
        if (kv.compare(0, 5, "hash=") == 0)
        {
            std::string_view v = kv.substr(5);
            if (v.size() <= 16 && is_hex_tok(v))
                hash_tok = lower_ascii(v);
        }
        else if (kv.compare(0, 5, "size=") == 0)
        {
            std::string_view v = kv.substr(5);
            uint64_t parsed = 0;
            auto res = std::from_chars(v.data(), v.data() + v.size(), parsed, 10);
            if (res.ec == std::errc() && res.ptr == v.data() + v.size() && parsed == sav_sz &&
                parsed <= (uint64_t)(std::numeric_limits<int64_t>::max)())
                size_val = (int64_t)parsed;
        }
        else if (kv.compare(0, 7, "sha256=") == 0)
        {
            std::string_view v = kv.substr(7);
            if (v.size() == 64 && is_hex_tok(v))
                sha_tok = lower_ascii(v);
        }
    }
    if (hash_tok.empty() || size_val <= 0)
        return false;
    out_hash = std::move(hash_tok);
    out_size = size_val;
    out_sha256 = std::move(sha_tok);
    return true;
}

bool pkg_id_of(const std::string &b, std::string &id)
{
    size_t nl = b.find('\n');
    std::string hdr =
        nl == std::string::npos ? (b.empty() ? std::string() : b.substr(0, b.size() - 1)) : b.substr(0, nl);
    for (auto &c : hdr)
        if ((uint8_t)c >= 0x80)
            c = '?';
    id.clear();
    size_t i = 0;
    auto sp = [](char c) { return c == ' ' || (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x1F); };
    while (i < hdr.size())
    {
        while (i < hdr.size() && sp(hdr[i]))
            ++i;
        size_t s = i;
        while (i < hdr.size() && !sp(hdr[i]))
            ++i;
        if (i > s && hdr.compare(s, 3, "id=") == 0 && i - s >= 3)
        {
            id = hdr.substr(s + 3, i - s - 3);
            return true;
        }
    }
    return false;
}

void SaveXfer::load_pkg()
{
    int64_t mt;
    uint64_t sz;
    if (!fs::stat(p(L"sx_out.pkg"), mt, sz))
    {
        has_pkg_ = false;
        pkg_.clear();
        pkg_ptr_.reset();
        has_pkg_id_ = false;
        pkg_id_.clear();
        return;
    }
    if (has_pkg_ && mt == pkg_mtime_ && sz == pkg_size_)
        return;
    std::string b;
    if (!fs::read(p(L"sx_out.pkg"), b))
        return;
    if (b.size() != sz)
        return;
    has_pkg_id_ = pkg_id_of(b, pkg_id_);
    pkg_ = std::move(b);
    pkg_ptr_ = std::make_shared<const std::string>(pkg_);
    pkg_mtime_ = mt;
    pkg_size_ = sz;
    has_pkg_ = true;
    pkg_crc_ = z::crc32(pkg_);
}

void SaveXfer::set_ram_builder(BuildPkgFn fn)
{
    ram_builder_ = std::move(fn);
}

void SaveXfer::put_pkg(const std::string &wid, std::string data, const std::string &base_hguid)
{
    const uint32_t crc = z::crc32(data);
    const std::string key = sx_pkg_key(wid, is_hex32(base_hguid) ? base_hguid : std::string());
    RamPkg rp;
    rp.crc = crc;
    rp.data = std::make_shared<const std::string>(std::move(data));
    rp.seq = ++ram_seq_;
    ram_pkgs_[key] = std::move(rp);
    while (ram_pkgs_.size() > 8)
    {
        auto old = ram_pkgs_.begin();
        for (auto it = ram_pkgs_.begin(); it != ram_pkgs_.end(); ++it)
            if (it->second.seq < old->second.seq)
                old = it;
        ram_pkgs_.erase(old);
    }
}

void SaveXfer::set_raw_want(std::string wid, std::string base_hguid, RecvPkgFn on_done)
{
    if (!mem_mode_ && part_)
        save_map();
    reset();
    has_want_ = false;
    want_id_.clear();
    want_base_hguid_.clear();
    raw_want_active_ = true;
    raw_want_id_ = std::move(wid);
    raw_base_hguid_ = is_hex32(base_hguid) ? std::move(base_hguid) : std::string();
    on_raw_done_ = std::move(on_done);
    want_chk_ = 0.0;
}

void SaveXfer::clear_raw_want()
{
    raw_want_active_ = false;
    raw_want_id_.clear();
    raw_base_hguid_.clear();
    on_raw_done_ = nullptr;
    want_chk_ = 0.0;
}

bool SaveXfer::on_want_cursor(const V &obj, const SendOk &send, SxSendCursor &cursor, double now,
                              int64_t alloc_rate_bps)
{
    now_ = now;
    const V *idv = obj.get("id");
    std::string wid = idv ? js::py_str(*idv) : std::string();
    if (!ascii_digits(wid))
        return true;
    last_serve_at_ = now_;
    std::string base_hguid;
    if (const V *bhv = obj.get("base_hguid"); bhv && bhv->t == V::string && is_hex32(bhv->s))
        base_hguid = bhv->s;
    const std::string key = sx_pkg_key(wid, base_hguid);
    auto rpi = ram_pkgs_.find(key);
    if (rpi == ram_pkgs_.end() && ram_builder_)
    {
        std::string rbuf;
        if (ram_builder_(wid, base_hguid, rbuf))
        {
            put_pkg(wid, std::move(rbuf), base_hguid);
            rpi = ram_pkgs_.find(key);
        }
        else if (rbuf == "WAIT")
        {
            V o = V::Object();
            o.set("id", V::Str(wid));
            o.set("st", V::Str("wait"));
            send(pack(T_SXI, o));
            return false;
        }
    }
    if (rpi == ram_pkgs_.end() && !base_hguid.empty())
        rpi = ram_pkgs_.find(wid);
    if (rpi != ram_pkgs_.end() && rpi->second.data)
    {
        rpi->second.seq = ++ram_seq_;
        cursor.enqueue(wid, rpi->second.data, rpi->second.crc, obj, now, alloc_rate_bps, send);
        return true;
    }
    load_pkg();
    if (!(has_pkg_id_ && pkg_id_ == wid && pkg_ptr_))
    {
        std::string want_line = build_sx_req_line(wid, obj);
        std::string cur;
        bool bad = false;
        if (!read_text_strip(p(L"sx_req.txt"), cur, bad))
            cur.clear();
        if (bad)
            throw SxError("UnicodeDecodeError('utf-8')");
        if (cur != want_line)
        {
            if (!fs::write(p(L"sx_req.txt.tmp"), fs::text_mode(want_line + "\n")))
                throw SxError("OSError('sx_req.txt.tmp')");
            if (!fs::replace(p(L"sx_req.txt.tmp"), p(L"sx_req.txt")))
                throw SxError("PermissionError('sx_req.txt')");
            stats.req++;
            say_(fmt("net.sx act=req_written req=%s file=sx_req.txt", wid.c_str()));
        }
        req_id_ = want_line;
        req_at_ = now_;
        V o = V::Object();
        o.set("id", V::Str(wid));
        o.set("st", V::Str("wait"));
        send(pack(T_SXI, o));
        return false;
    }
    cursor.enqueue(wid, pkg_ptr_, pkg_crc_, obj, now, alloc_rate_bps, send);
    return true;
}

bool SaveXfer::feed_checked_cursor(std::string_view data, const SendOk &send, SxSendCursor &cursor, double now,
                                   int64_t alloc_rate_bps)
{
    if (data.size() < 4)
    {
        stats.bad++;
        return false;
    }
    uint8_t typ = (uint8_t)data[3];
    if (typ == T_SXC)
    {
        on_chunk(data);
        return false;
    }
    uint8_t t2;
    V obj;
    std::string err;
    if (unpack(data, t2, obj, err) != Unpack::ok)
        throw SxError(err);
    if (obj.t != V::object)
        throw SxError("AttributeError('not an object')");
    if (typ == T_SXW)
        return on_want_cursor(obj, send, cursor, now, alloc_rate_bps);
    if (typ == T_SXI)
        on_info(obj);
    return false;
}

void SxSendCursor::reset()
{
    wid.clear();
    wid_n = 0;
    wid_ok = false;
    pkg.reset();
    crc = 0;
    total_chunks = 0;
    pending.clear();
    queued_bm.clear();
    sent_bm.clear();
    retx_n = 0;
    until_at = 0.0;
    backoff_s = 0.0;
    last_want_at = -1e9;
}

bool SxSendCursor::enqueue(const std::string &w, std::shared_ptr<const std::string> p, uint32_t pkg_crc,
                           const js::V &obj, double now, int64_t alloc_rate_bps, const SaveXfer::SendOk &send)
{
    if (!p)
        return false;
    const uint64_t n = (p->size() + SX_CH - 1) / SX_CH;
    if (w != wid || p != pkg || pkg_crc != crc || n != total_chunks)
    {
        wid = w;
        wid_n = 0;
        auto pr = std::from_chars(wid.data(), wid.data() + wid.size(), wid_n);
        wid_ok = !wid.empty() && pr.ec == std::errc() && pr.ptr == wid.data() + wid.size();
        pkg = std::move(p);
        crc = pkg_crc;
        total_chunks = n;
        pending.clear();
        queued_bm.assign((size_t)std::min<uint64_t>(n, (uint64_t)SX_MAX_N), 0);
        sent_bm.assign(queued_bm.size(), 0);
        until_at = 0.0;
        backoff_s = 0.0;
    }
    last_want_at = now;

    V o = V::Object();
    o.set("id", V::Str(wid));
    o.set("st", V::Str("ok"));
    o.set("size", V::Int((int64_t)pkg->size()));
    o.set("crc", V::Int((int64_t)crc));
    o.set("ch", V::Int((int64_t)SX_CH));
    if (alloc_rate_bps > 0)
        o.set("rate", V::Int(alloc_rate_bps));
    if (!send(pack(T_SXI, o)))
        return false;

    const V *r = obj.get("r");
    if (!r)
        return true;
    if (r->t != V::array)
        throw SxError("TypeError('r')");
    size_t lim = std::min<size_t>(r->a.size(), 16);
    for (size_t ri = 0; ri < lim; ++ri)
    {
        const V &pair = r->a[ri];
        if (pair.t != V::array || pair.a.size() != 2)
            throw SxError("ValueError('r pair')");
        int64_t a = 0, b = 0;
        if (!py_int(pair.a[0], a) || !py_int(pair.a[1], b))
            throw SxError("ValueError('r value')");
        int64_t lo = std::max<int64_t>(0, a);
        int64_t hi = std::min<int64_t>((int64_t)total_chunks, b + 1);
        for (int64_t i = lo; i < hi; ++i)
        {
            if (!wid_ok || i > 0xFFFFFFFFll)
                throw SxError("error('argument out of range')");
            size_t idx = (size_t)i;
            if (idx < queued_bm.size() && !queued_bm[idx])
            {
                queued_bm[idx] = 1;
                pending.push_back((uint32_t)idx);
            }
        }
    }
    return true;
}

void SxSendCursor::drain(double now, double rate_bps, double max_burst_b, const SaveXfer::SendOk &send, SxStats &stats)
{
    // A drain call happens at most once per app tick, and a tick can take tens
    // of milliseconds while the disk is busy. Let the bucket accumulate a
    // quarter second of the rate; the average rate is still enforced, so a slow
    // path is paced the same and only a stalled loop can catch up.
    max_burst_b = std::max(max_burst_b, std::clamp(rate_bps * 0.25, 16.0 * 1024.0, 128.0 * 1024.0));
    if (last_refill_at < 0.0)
    {
        last_refill_at = now;
        tokens_b = max_burst_b;
    }
    else
    {
        double dt = std::clamp(now - last_refill_at, 0.0, 0.5);
        last_refill_at = now;
        tokens_b = std::min(max_burst_b, tokens_b + dt * rate_bps);
    }
    if (pending.empty() || !pkg)
        return;
    if (until_at > 0.0 && now < until_at)
        return;
    while (!pending.empty())
    {
        const uint32_t i = pending.front();
        const size_t off = (size_t)i * SX_CH;
        const size_t plen = off < pkg->size() ? std::min<size_t>(SX_CH, pkg->size() - off) : 0;
        const size_t wire_sz = 16 + plen;
        if (tokens_b < std::min<double>((double)wire_sz, max_burst_b))
            break;
        std::string d = "S2";
        d.reserve(wire_sz);
        d.push_back((char)PROTO);
        d.push_back((char)T_SXC);
        for (int s = 0; s < 8; ++s)
            d.push_back((char)((wid_n >> (8 * s)) & 0xFF));
        for (int s = 0; s < 4; ++s)
            d.push_back((char)((i >> (8 * s)) & 0xFF));
        if (plen > 0)
            d.append(*pkg, off, plen);
        if (!send(d))
        {
            backoff_s = backoff_s > 0.0 ? std::min(SX_BACKOFF_MAX, backoff_s * 2.0) : 0.05;
            until_at = now + backoff_s;
            break;
        }
        pending.pop_front();
        if (i < queued_bm.size())
            queued_bm[i] = 0;
        if (i < sent_bm.size())
        {
            if (sent_bm[i])
                ++retx_n;
            sent_bm[i] = 1;
        }
        tokens_b = std::max(0.0, tokens_b - (double)wire_sz);
        backoff_s = 0.0;
        until_at = 0.0;
        stats.sent++;
    }
}

void SaveXfer::on_want(const V &obj, const SendOk &send)
{
    const V *idv = obj.get("id");
    std::string wid = idv ? js::py_str(*idv) : std::string();
    if (!ascii_digits(wid))
        return;
    last_serve_at_ = now_;
    std::string base_hguid;
    if (const V *bhv = obj.get("base_hguid"); bhv && bhv->t == V::string && is_hex32(bhv->s))
        base_hguid = bhv->s;
    const std::string key = sx_pkg_key(wid, base_hguid);
    auto rpi = ram_pkgs_.find(key);
    if (rpi == ram_pkgs_.end() && ram_builder_)
    {
        std::string rbuf;
        if (ram_builder_(wid, base_hguid, rbuf))
        {
            put_pkg(wid, std::move(rbuf), base_hguid);
            rpi = ram_pkgs_.find(key);
        }
        else if (rbuf == "WAIT")
        {
            V o = V::Object();
            o.set("id", V::Str(wid));
            o.set("st", V::Str("wait"));
            send(pack(T_SXI, o));
            return;
        }
    }
    if (rpi == ram_pkgs_.end() && !base_hguid.empty())
        rpi = ram_pkgs_.find(wid);
    if (rpi != ram_pkgs_.end() && rpi->second.data)
    {
        rpi->second.seq = ++ram_seq_;
        if (serve_until_ > 0.0 && now_ < serve_until_)
            return;
        if (!serve_checked(wid, *rpi->second.data, rpi->second.crc, obj, send, stats, serve_win_))
        {
            serve_win_ = std::max(SX_WIN_MIN, serve_win_ / 2);
            serve_backoff_ = serve_backoff_ > 0.0 ? std::min(SX_BACKOFF_MAX, serve_backoff_ * 2.0) : 0.05;
            serve_until_ = now_ + serve_backoff_;
        }
        else
        {
            serve_backoff_ = 0.0;
            serve_until_ = 0.0;
        }
        return;
    }
    load_pkg();
    if (!(has_pkg_id_ && pkg_id_ == wid))
    {
        std::string want_line = build_sx_req_line(wid, obj);
        std::string cur;
        bool bad = false;
        if (!read_text_strip(p(L"sx_req.txt"), cur, bad))
            cur.clear();
        if (bad)
            throw SxError("UnicodeDecodeError('utf-8')");
        if (cur != want_line)
        {
            if (!fs::write(p(L"sx_req.txt.tmp"), fs::text_mode(want_line + "\n")))
                throw SxError("OSError('sx_req.txt.tmp')");
            if (!fs::replace(p(L"sx_req.txt.tmp"), p(L"sx_req.txt")))
                throw SxError("PermissionError('sx_req.txt')");
            stats.req++;
            say_(fmt("net.sx act=req_written req=%s file=sx_req.txt", wid.c_str()));
        }
        req_id_ = want_line;
        req_at_ = now_;
        V o = V::Object();
        o.set("id", V::Str(wid));
        o.set("st", V::Str("wait"));
        send(pack(T_SXI, o));
        return;
    }
    if (serve_until_ > 0.0 && now_ < serve_until_)
        return;
    if (!serve_checked(wid, pkg_, pkg_crc_, obj, send, stats, serve_win_))
    {
        serve_win_ = std::max(SX_WIN_MIN, serve_win_ / 2);
        serve_backoff_ = serve_backoff_ > 0.0 ? std::min(SX_BACKOFF_MAX, serve_backoff_ * 2.0) : 0.05;
        serve_until_ = now_ + serve_backoff_;
    }
    else
    {
        serve_backoff_ = 0.0;
        serve_until_ = 0.0;
        serve_win_ = std::min(SX_WIN, serve_win_ + 4);
    }
}

void SaveXfer::serve(const std::string &wid, const std::string &pkg_, uint32_t pkg_crc_, const V &obj, const Send &send,
                     SxStats &stats)
{
    serve_checked(
        wid, pkg_, pkg_crc_, obj,
        [&](const std::string &d) {
            send(d);
            return true;
        },
        stats, SX_WIN);
}

bool SaveXfer::serve_checked(const std::string &wid, const std::string &pkg_, uint32_t pkg_crc_, const V &obj,
                             const SendOk &send, SxStats &stats, int max_chunks)
{
    uint64_t n = (pkg_.size() + SX_CH - 1) / SX_CH;
    V o = V::Object();
    o.set("id", V::Str(wid));
    o.set("st", V::Str("ok"));
    o.set("size", V::Int((int64_t)pkg_.size()));
    o.set("crc", V::Int((int64_t)pkg_crc_));
    o.set("ch", V::Int((int64_t)SX_CH));
    if (!send(pack(T_SXI, o)))
        return false;
    uint64_t widn = 0;
    auto pr = std::from_chars(wid.data(), wid.data() + wid.size(), widn);
    bool wid_ok = pr.ec == std::errc();
    int k = 0;
    const int cap = std::clamp(max_chunks, 1, SX_WIN);
    const V *r = obj.get("r");
    if (!r)
        return true;
    if (r->t != V::array)
        throw SxError("TypeError('r')");
    size_t lim = std::min<size_t>(r->a.size(), 16);
    for (size_t ri = 0; ri < lim; ++ri)
    {
        const V &pair = r->a[ri];
        if (pair.t != V::array || pair.a.size() != 2)
            throw SxError("ValueError('r pair')");
        int64_t a, b;
        if (!py_int(pair.a[0], a) || !py_int(pair.a[1], b))
            throw SxError("ValueError('r value')");
        int64_t lo = std::max<int64_t>(0, a);
        int64_t hi = std::min<int64_t>((int64_t)n, b + 1);
        for (int64_t i = lo; i < hi; ++i)
        {
            if (k >= cap)
                return true;
            if (!wid_ok || i > 0xFFFFFFFFll)
                throw SxError("error('argument out of range')");
            std::string d = "S2";
            d.push_back((char)PROTO);
            d.push_back((char)T_SXC);
            for (int s = 0; s < 8; ++s)
                d.push_back((char)((widn >> (8 * s)) & 0xFF));
            uint32_t i32 = (uint32_t)i;
            for (int s = 0; s < 4; ++s)
                d.push_back((char)((i32 >> (8 * s)) & 0xFF));
            size_t off = (size_t)i * SX_CH;
            d.append(pkg_, off, std::min<size_t>(SX_CH, pkg_.size() - off));
            if (!send(d))
                return false;
            ++k;
            stats.sent++;
        }
    }
    return true;
}

void SaveXfer::reset()
{
    if (part_)
    {
        std::fclose((std::FILE *)part_);
        part_ = nullptr;
    }
    mem_mode_ = false;
    mem_buf_.clear();
    has_info_ = false;
    map_dirty_ = false;
    got_.clear();
    asked_.clear();
    cwnd_ = SX_WIN_INIT;
    cwnd_cap_ = SX_WIN;
    cwnd_acc_ = 0;
    retry_s_ = SX_RETRY;
    retry_floor_ = SX_RETRY;
    rtt_est_ = 0.0;
    last_cut_ = -1e9;
    want_backoff_ = 0.0;
    info_req_at_ = -1e9;
    info_req_n_ = 0;
    remaining_ = 0;
    expected_wid_ = 0;
    expected_ok_ = false;
    last_recv_ = 0;
    last_stall_ = 0;
    stats.n = 0;
    stats.got = 0;
    stats.asked = 0;
}

void SaveXfer::start(const V &info)
{
    int64_t size, crc, ch;
    const V *a = info.get("size");
    const V *b = info.get("crc");
    const V *c = info.get("ch");
    if (!a || !b || !c)
        throw SxError("KeyError('size')");
    if (!py_int(*a, size) || !py_int(*b, crc) || !py_int(*c, ch))
        throw SxError("ValueError('info')");
    if (ch == 0)
        throw SxError("ZeroDivisionError('integer division or modulo by zero')");
    if (size <= 0 || ch < 0)
        throw SxError("ValueError('non-positive size')");
    if (size > SX_MAX_SIZE || ch > SX_MAX_CH || ((uint64_t)size + (uint64_t)ch - 1) / (uint64_t)ch > SX_MAX_N)
        throw SxError("ValueError('size or chunk too large')");
    uint64_t n = ((uint64_t)size + (uint64_t)ch - 1) / (uint64_t)ch;
    std::string head = fmt("%s %lld %lld %lld\n", want_id_.c_str(), (long long)size, (long long)crc, (long long)ch);
    std::vector<uint8_t> got((size_t)n, 0);
    if (raw_want_active_ && on_raw_done_)
    {
        mem_mode_ = true;
        mem_buf_.assign((size_t)size, '\0');
        part_ = nullptr;
    }
    else
    {
        mem_mode_ = false;
        mem_buf_.clear();
        std::string m;
        if (fs::read(p(L"sx_in.map"), m))
        {
            size_t nl = m.find('\n');
            std::string mh = nl == std::string::npos ? std::string() : m.substr(0, nl + 1);
            for (auto &ch2 : mh)
                if ((uint8_t)ch2 >= 0x80)
                    ch2 = '?';
            int64_t pm;
            uint64_t psz;
            if (nl != std::string::npos && mh == head && m.size() - nl - 1 == n)
            {
                if (!fs::stat(p(L"sx_in.part"), pm, psz))
                    psz = UINT64_MAX;
                if (psz == (uint64_t)size)
                {
                    got.assign(m.begin() + (ptrdiff_t)nl + 1, m.end());
                    uint64_t sum = 0;
                    for (auto &g : got)
                    {
                        if (g)
                        {
                            g = 1;
                            ++sum;
                        }
                    }
                    say_(fmt("net.sx act=resume req=%s got=%llu total=%llu", want_id_.c_str(), (unsigned long long)sum,
                             (unsigned long long)n));
                }
            }
        }
        bool any = false;
        for (auto g : got)
            if (g)
            {
                any = true;
                break;
            }
        if (!any)
        {
            HANDLE h = CreateFileW(p(L"sx_in.part").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                throw SxError("OSError('sx_in.part')");
            LARGE_INTEGER li;
            li.QuadPart = size;
            bool ok = SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && SetEndOfFile(h);
            CloseHandle(h);
            if (!ok)
                throw SxError("OSError('sx_in.part truncate')");
        }
        std::FILE *f = nullptr;
        _wfopen_s(&f, p(L"sx_in.part").c_str(), L"r+b");
        if (!f)
            throw SxError("OSError('sx_in.part open')");
        part_ = f;
    }
    has_info_ = true;
    start_at_ = now_;
    size_ = (uint64_t)size;
    crc_ = (uint32_t)crc;
    ch_ = (uint64_t)ch;
    n_ = n;
    head_ = head;
    got_ = std::move(got);
    remaining_ = 0;
    for (uint8_t g : got_)
        if (!g)
            ++remaining_;
    expected_ok_ = false;
    expected_wid_ = 0;
    {
        uint64_t ev = 0;
        auto [ptr, ec] = std::from_chars(want_id_.data(), want_id_.data() + want_id_.size(), ev);
        expected_wid_ = ev;
        expected_ok_ = !want_id_.empty() && ec == std::errc() && ptr == want_id_.data() + want_id_.size() &&
                       std::to_string(ev) == want_id_;
    }
    cwnd_ = SX_WIN_INIT;
    cwnd_cap_ = SX_WIN;
    cwnd_acc_ = 0;
    retry_s_ = SX_RETRY;
    retry_floor_ = SX_RETRY;
    rtt_est_ = 0.0;
    last_cut_ = -1e9;
    want_backoff_ = 0.0;
    asked_.clear();
    if (info_req_n_ > 0 && now_ - info_req_at_ < retry_s_)
    {
        uint64_t pre = std::min<uint64_t>(n, info_req_n_);
        for (uint64_t j = 0; j < pre; ++j)
            if (!got_[(size_t)j])
                asked_[j] = info_req_at_;
    }
    stats.n = n;
    stats.got = n - remaining_;
    stats.asked = asked_.size();
    last_recv_ = now_;
    last_stall_ = 0;
    if (!expected_ok_)
        say_(fmt("net.sx act=bad_req_id req=%s why=non_canonical", want_id_.c_str()));
    map_dirty_ = true;
}

void SaveXfer::save_map()
{
    std::string m = head_;
    m.append(reinterpret_cast<const char *>(got_.data()), got_.size());
    if (!fs::write(p(L"sx_in.map.tmp"), m) || !fs::replace(p(L"sx_in.map.tmp"), p(L"sx_in.map")))
        throw SxError("OSError('sx_in.map')");
    uint64_t sum = n_ - remaining_;
    std::string pr =
        fs::text_mode(fmt("%s %llu/%llu\n", want_id_.c_str(), (unsigned long long)sum, (unsigned long long)n_));
    if (!fs::write(p(L"sx_in.prog.tmp"), pr) || !fs::replace(p(L"sx_in.prog.tmp"), p(L"sx_in.prog")))
        throw SxError("OSError('sx_in.prog')");
    map_dirty_ = false;
}

void SaveXfer::finish()
{
    if (part_)
    {
        std::fclose((std::FILE *)part_);
        part_ = nullptr;
    }
    if (mem_mode_)
    {
        if (z::crc32(mem_buf_) != crc_)
        {
            stats.crcbad++;
            say_(fmt("net.sx act=crc_bad req=%s retry=%llu mem=1", want_id_.c_str(),
                     (unsigned long long)(stats.crc_retry + 1)));
            got_.assign((size_t)n_, 0);
            remaining_ = n_;
            stats.got = 0;
            stats.asked = 0;
            stats.crc_retry++;
            last_recv_ = now_;
            asked_.clear();
            map_dirty_ = false;
            return;
        }
        stats.done++;
        double sx_el = std::max(0.001, now_ - start_at_);
        double sx_kbps = (double)mem_buf_.size() / (1024.0 * sx_el);
        say_(fmt("net.sx act=complete req=%s size_b=%llu dur_s=%.2f rate_kbps=%.1f dup=%llu crc_retry=%llu mem=1",
                 want_id_.c_str(), (unsigned long long)mem_buf_.size(), sx_el, sx_kbps, (unsigned long long)stats.dup,
                 (unsigned long long)stats.crc_retry));
        std::string done_wid = want_id_;
        std::string done_buf = std::move(mem_buf_);
        RecvPkgFn cb = std::move(on_raw_done_);
        raw_want_active_ = false;
        raw_want_id_.clear();
        raw_base_hguid_.clear();
        on_raw_done_ = nullptr;
        reset();
        want_id_ = "done:" + done_wid;
        want_base_hguid_.clear();
        if (cb)
            cb(done_wid, std::move(done_buf));
        return;
    }
    std::string b;
    if (!fs::read(p(L"sx_in.part"), b))
    {
        reset();
        throw SxError("OSError('sx_in.part read')");
    }
    if (z::crc32(b) != crc_)
    {
        stats.crcbad++;
        say_(fmt("net.sx act=crc_bad req=%s retry=%llu", want_id_.c_str(), (unsigned long long)(stats.crc_retry + 1)));
        got_.assign((size_t)n_, 0);
        remaining_ = n_;
        stats.got = 0;
        stats.asked = 0;
        stats.crc_retry++;
        last_recv_ = now_;
        asked_.clear();
        map_dirty_ = true;
        HANDLE h = CreateFileW(p(L"sx_in.part").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            reset();
            throw SxError("OSError('sx_in.part truncate')");
        }
        LARGE_INTEGER li;
        li.QuadPart = size_;
        bool tok = SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && SetEndOfFile(h);
        CloseHandle(h);
        if (!tok)
        {
            reset();
            throw SxError("OSError('sx_in.part truncate')");
        }
        std::FILE *f = nullptr;
        _wfopen_s(&f, p(L"sx_in.part").c_str(), L"r+b");
        if (!f)
        {
            reset();
            throw SxError("OSError('sx_in.part reopen')");
        }
        part_ = f;
        return;
    }
    bool repOk = false;
    for (int tries = 0; tries < 5 && !repOk; ++tries)
    {
        repOk = fs::replace(p(L"sx_in.part"), p(L"sx_in.pkg"));
        if (!repOk)
            Sleep(10);
    }
    if (!repOk)
    {
        reset();
        throw SxError("PermissionError('sx_in.pkg')");
    }
    DeleteFileW(p(L"sx_in.map").c_str());
    fs::write(p(L"sx_in.prog"), fs::text_mode(fmt("%s %llu/%llu done\n", want_id_.c_str(), (unsigned long long)n_,
                                                  (unsigned long long)n_)));
    stats.done++;
    double sx_el = std::max(0.001, now_ - start_at_);
    double sx_kbps = (double)b.size() / (1024.0 * sx_el);
    say_(fmt("net.sx act=complete req=%s size_b=%llu dur_s=%.2f rate_kbps=%.1f dup=%llu crc_retry=%llu",
             want_id_.c_str(), (unsigned long long)b.size(), sx_el, sx_kbps, (unsigned long long)stats.dup,
             (unsigned long long)stats.crc_retry));
    reset();
    want_id_ = "done:" + want_id_;
    want_base_hguid_.clear();
}

void SaveXfer::on_info(const V &obj)
{
    if (!has_want_ || want_id_.rfind("done:", 0) == 0)
        return;
    const V *idv = obj.get("id");
    std::string id = idv ? js::py_str(*idv) : std::string("None");
    if (id != want_id_)
        return;
    const V *st = obj.get("st");
    if (!st || st->t != V::string || st->s != "ok")
        return;
    if (!has_info_)
        start(obj);
    if (const V *rv = obj.get("rate"); rv && rv->is_num() && rv->num() > 0.0)
    {
        int cap = (int)std::lround(rv->num() * 0.45 / (double)SX_CH);
        cwnd_cap_ = std::clamp(cap, SX_WIN_MIN, SX_WIN);
        if (cwnd_ > cwnd_cap_)
            cwnd_ = cwnd_cap_;
        retry_floor_ = std::clamp((double)(cwnd_cap_ * (int)SX_CH) / rv->num() * 1.6 + 0.25, SX_RETRY, SX_RETRY_MAX);
        retry_s_ = std::max(retry_s_, retry_floor_);
    }
}

void SaveXfer::on_chunk(std::string_view data)
{
    if (!has_info_ || (!mem_mode_ && !part_) || data.size() < 16)
    {
        stats.bad++;
        return;
    }
    uint64_t wid = 0;
    uint32_t i = 0;
    for (int s = 0; s < 8; ++s)
        wid |= (uint64_t)(uint8_t)data[4 + s] << (8 * s);
    for (int s = 0; s < 4; ++s)
        i |= (uint32_t)(uint8_t)data[12 + s] << (8 * s);
    if (!expected_ok_ || wid != expected_wid_)
    {
        stats.stale++;
        return;
    }
    if (i >= n_)
    {
        stats.bad++;
        return;
    }
    if (got_[i])
    {
        stats.dup++;
        if (now_ - last_cut_ >= 0.25)
        {
            last_cut_ = now_;
            cwnd_ = std::max(SX_WIN_MIN, (cwnd_ * 3) / 4);
            retry_s_ = std::min(SX_RETRY_MAX, retry_s_ * 1.25);
            cwnd_acc_ = 0;
        }
        return;
    }
    uint64_t off = (uint64_t)i * (uint64_t)ch_;
    uint64_t len = data.size() - 16;
    if (off >= (uint64_t)size_)
    {
        stats.bad++;
        return;
    }
    const uint64_t need = std::min<uint64_t>(ch_, size_ - off);
    if (len != need)
    {
        stats.bad++;
        return;
    }
    if (mem_mode_)
    {
        if (off + len > mem_buf_.size())
        {
            stats.bad++;
            return;
        }
        std::memcpy(mem_buf_.data() + off, data.data() + 16, (size_t)len);
    }
    else
    {
        std::FILE *f = (std::FILE *)part_;
        if (_fseeki64(f, (int64_t)off, SEEK_SET) != 0 ||
            std::fwrite(data.data() + 16, 1, (size_t)len, f) != (size_t)len)
        {
            reset();
            throw SxError("OSError('sx_in.part write')");
        }
    }
    got_[i] = 1;
    if (remaining_)
        --remaining_;
    stats.got = n_ - remaining_;
    stats.recv++;
    last_recv_ = now_;
    if (!mem_mode_)
        map_dirty_ = true;
    double sample = 0.0;
    bool had_ask = false;
    if (auto it = asked_.find(i); it != asked_.end())
    {
        sample = std::max(0.0, now_ - it->second);
        had_ask = true;
        asked_.erase(it);
    }
    if (had_ask)
    {
        if (rtt_est_ <= 0.0)
            rtt_est_ = sample;
        else
            rtt_est_ = 0.875 * rtt_est_ + 0.125 * sample;
        double want_retry = std::clamp(std::max(retry_floor_, rtt_est_ * 2.5 + 0.15), retry_floor_, SX_RETRY_MAX);
        if (want_retry > retry_s_)
            retry_s_ = want_retry;
        else
            retry_s_ = 0.95 * retry_s_ + 0.05 * want_retry;
    }
    if (cwnd_ < cwnd_cap_)
    {
        if (!had_ask || sample < 0.08)
        {
            cwnd_ = std::min(cwnd_cap_, cwnd_ + 1);
        }
        else if (++cwnd_acc_ >= 4)
        {
            cwnd_acc_ = 0;
            cwnd_ = std::min(cwnd_cap_, cwnd_ + 1);
        }
    }
    stats.asked = asked_.size();
    if (remaining_ == 0)
        finish();
}

void SaveXfer::tick(double now, const Send &send)
{
    tick_checked(now, [&](const std::string &d) {
        send(d);
        return true;
    });
}

void SaveXfer::tick_checked(double now, const SendOk &send)
{
    now_ = now;
    if (has_info_ && want_id_.rfind("done:", 0) != 0)
    {
        stats.n = n_;
        stats.got = n_ - remaining_;
        stats.asked = asked_.size();
    }
    if (has_info_ && want_id_.rfind("done:", 0) != 0 && n_ > 0 && remaining_ > 0 && now - last_recv_ >= 10 &&
        now - last_stall_ >= 10)
    {
        last_stall_ = now;
        say_(fmt("net.sx act=stalled req=%s got=%llu total=%llu age_s=%.1f asked=%llu dup=%llu", want_id_.c_str(),
                 (unsigned long long)(n_ - remaining_), (unsigned long long)n_, now - last_recv_,
                 (unsigned long long)asked_.size(), (unsigned long long)stats.dup));
    }
    if (!req_id_.empty() && now - req_at_ > SX_REQ_LIVE)
    {
        std::string cur;
        bool bad = false;
        if (read_text_strip(p(L"sx_req.txt"), cur, bad) && !bad && cur == req_id_ &&
            DeleteFileW(p(L"sx_req.txt").c_str()))
            say_(fmt("net.sx act=req_dropped req=%s why=no_client", req_id_.c_str()));
        req_id_.clear();
    }
    auto done = [&] { return want_id_.rfind("done:", 0) == 0; };
    if (now >= want_chk_)
    {
        want_chk_ = now + 0.25;
        std::string wid, bh;
        if (raw_want_active_)
        {
            wid = raw_want_id_;
            bh = raw_base_hguid_;
        }
        else
        {
            std::string raw_line;
            bool bad = false;
            if (!read_text_strip(p(L"sx_want.txt"), raw_line, bad))
                raw_line.clear();
            if (bad)
                throw SxError("UnicodeDecodeError('utf-8')");
            auto sp = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
            size_t i = 0;
            while (i < raw_line.size() && sp(raw_line[i]))
                ++i;
            size_t s = i;
            while (i < raw_line.size() && !sp(raw_line[i]))
                ++i;
            wid = raw_line.substr(s, i - s);
            while (i < raw_line.size())
            {
                while (i < raw_line.size() && sp(raw_line[i]))
                    ++i;
                size_t ks = i;
                while (i < raw_line.size() && !sp(raw_line[i]))
                    ++i;
                std::string_view kv(raw_line.data() + ks, i - ks);
                if (kv.rfind("base_hguid=", 0) == 0 && is_hex32(kv.substr(11)))
                    bh.assign(kv.substr(11));
            }
        }
        bool none = !ascii_digits(wid);
        if (none)
        {
            if (has_want_ && !done())
            {
                if (!mem_mode_ && part_)
                    save_map();
                reset();
            }
            has_want_ = false;
            want_id_.clear();
            want_base_hguid_.clear();
        }
        else if ((!has_want_ || wid != want_id_ || bh != want_base_hguid_) && !(has_want_ && want_id_ == "done:" + wid))
        {
            if (!mem_mode_ && part_)
                save_map();
            reset();
            has_want_ = true;
            want_id_ = wid;
            want_base_hguid_ = bh;
            start_at_ = now;
            say_(fmt("net.sx act=ask req=%s", wid.c_str()));
        }
    }
    if (!has_want_ || done() || now < next_want_)
        return;
    next_want_ = now + SX_GAP;
    if (!has_info_)
    {
        if (now - last_info_ask_ >= 0.5)
        {
            last_info_ask_ = now;
            V o = V::Object();
            o.set("id", V::Str(want_id_));
            if (!want_base_hguid_.empty())
                o.set("base_hguid", V::Str(want_base_hguid_));
            V r = V::Arr();
            V pr = V::Arr();
            pr.a.push_back(V::Int(0));
            pr.a.push_back(V::Int(SX_WIN_MIN - 1));
            r.a.push_back(std::move(pr));
            o.set("r", std::move(r));
            std::string chash, csha256;
            int64_t csize = 0;
            if (read_wp_cache_meta(p(L"wp_cache.txt"), p(L"wp_cache.sav"), chash, csize, csha256))
            {
                o.set("hash", V::Str(chash));
                o.set("size", V::Int(csize));
                if (!csha256.empty())
                    o.set("sha256", V::Str(csha256));
            }
            if (send(pack(T_SXW, o)))
            {
                info_req_at_ = now;
                info_req_n_ = (uint64_t)SX_WIN_MIN;
                want_backoff_ = 0.0;
            }
            else
            {
                want_backoff_ = want_backoff_ > 0.0 ? std::min(SX_BACKOFF_MAX, want_backoff_ * 2.0) : SX_GAP;
                next_want_ = now + want_backoff_;
            }
        }
        return;
    }
    const double cur_retry = retry_s_;
    int fresh_inflight = 0;
    int expired = 0;
    for (auto it = asked_.begin(); it != asked_.end();)
    {
        if (it->first >= n_ || got_[(size_t)it->first])
        {
            it = asked_.erase(it);
            continue;
        }
        if (now - it->second < cur_retry)
            ++fresh_inflight;
        else
            ++expired;
        ++it;
    }
    if (expired > 0 && now - last_cut_ >= cur_retry)
    {
        last_cut_ = now;
        cwnd_ = std::max(SX_WIN_MIN, cwnd_ / 2);
        retry_s_ = std::min(SX_RETRY_MAX, retry_s_ * 1.25);
        cwnd_acc_ = 0;
    }
    const int budget = std::min(cwnd_cap_, cwnd_) - fresh_inflight;
    if (budget > 0)
    {
        V r = V::Arr();
        int k = 0;
        uint64_t i = 0;
        std::vector<uint64_t> newly_asked;
        newly_asked.reserve((size_t)budget);
        auto askable = [&](uint64_t j) {
            if (got_[(size_t)j])
                return false;
            auto it = asked_.find(j);
            double at = it == asked_.end() ? -1e9 : it->second;
            return now - at >= cur_retry;
        };
        while (i < n_ && k < budget && r.a.size() < 16)
        {
            if (askable(i))
            {
                uint64_t a = i;
                while (i < n_ && k < budget && askable(i))
                {
                    newly_asked.push_back(i);
                    ++i;
                    ++k;
                }
                V pr = V::Arr();
                pr.a.push_back(V::Int((int64_t)a));
                pr.a.push_back(V::Int((int64_t)i - 1));
                r.a.push_back(std::move(pr));
            }
            else
                ++i;
        }
        if (!r.a.empty())
        {
            V o = V::Object();
            o.set("id", V::Str(want_id_));
            if (!want_base_hguid_.empty())
                o.set("base_hguid", V::Str(want_base_hguid_));
            o.set("r", std::move(r));
            if (send(pack(T_SXW, o)))
            {
                for (uint64_t idx : newly_asked)
                    asked_[idx] = now;
                want_backoff_ = 0.0;
            }
            else
            {
                want_backoff_ = want_backoff_ > 0.0 ? std::min(SX_BACKOFF_MAX, want_backoff_ * 2.0) : SX_GAP;
                next_want_ = now + want_backoff_;
                cwnd_ = std::max(SX_WIN_MIN, cwnd_ / 2);
                cwnd_acc_ = 0;
            }
            stats.asked = asked_.size();
        }
    }
    if (!mem_mode_ && map_dirty_ && now >= map_at_)
    {
        map_at_ = now + 1.0;
        save_map();
    }
}

void SaveXfer::feed(std::string_view data, const Send &send)
{
    feed_checked(data, [&](const std::string &d) {
        send(d);
        return true;
    });
}

void SaveXfer::feed_checked(std::string_view data, const SendOk &send)
{
    if (data.size() < 4)
    {
        stats.bad++;
        return;
    }
    uint8_t typ = (uint8_t)data[3];
    if (typ == T_SXC)
    {
        on_chunk(data);
        return;
    }
    uint8_t t2;
    V obj;
    std::string err;
    if (unpack(data, t2, obj, err) != Unpack::ok)
        throw SxError(err);
    if (obj.t != V::object)
        throw SxError("AttributeError('not an object')");
    if (typ == T_SXW)
        on_want(obj, send);
    else if (typ == T_SXI)
        on_info(obj);
}
} // namespace proto

namespace disc
{
namespace
{
bool unpack_t(std::string_view dg, uint8_t want, js::V &o)
{
    if (dg.size() < 5 || dg[0] != 'S' || dg[1] != '2' || (uint8_t)dg[2] != proto::PROTO || (uint8_t)dg[3] != want)
        return false;
    uint8_t t = 0;
    std::string err;
    return proto::unpack(dg, t, o, err) == proto::Unpack::ok && t == want && o.t == js::V::object;
}

int64_t iget(const js::V &o, const char *k, int64_t d)
{
    int64_t x = d;
    if (const js::V *v = o.get(k))
        if (!py_int(*v, x))
            x = d;
    return x;
}

std::string sget(const js::V &o, const char *k, size_t maxlen)
{
    const js::V *v = o.get(k);
    if (!v || v->t != js::V::string)
        return {};
    std::string r = v->s.substr(0, maxlen);
    for (char &c : r)
        if ((unsigned char)c < 0x20)
            c = ' ';
    return r;
}
} // namespace

std::string probe(int64_t nonce)
{
    js::V o = js::V::Object();
    o.set("nola", js::V::Int(1));
    o.set("nonce", js::V::Int(nonce));
    return proto::pack(proto::T_DISC, o);
}

bool is_probe(std::string_view dg, int64_t &nonce)
{
    js::V o;
    if (!unpack_t(dg, proto::T_DISC, o) || iget(o, "nola", 0) != 1)
        return false;
    nonce = iget(o, "nonce", 0);
    return true;
}

std::string reply(const Info &i, int64_t nonce)
{
    js::V o = js::V::Object();
    o.set("nola", js::V::Int(1));
    o.set("nonce", js::V::Int(nonce));
    o.set("name", js::V::Str(i.name));
    o.set("id", js::V::Str(i.id));
    o.set("n", js::V::Int(i.n));
    o.set("max", js::V::Int(i.max));
    o.set("port", js::V::Int(i.port));
    o.set("hub", js::V::Int(i.hub ? 1 : 0));
    o.set("ready", js::V::Int(i.ready ? 1 : 0));
    if (!i.wire.empty())
        o.set("wire", js::V::Str(i.wire));
    return proto::pack(proto::T_DISCR, o);
}

bool parse_reply(std::string_view dg, Host &h, int64_t &nonce)
{
    js::V o;
    if (!unpack_t(dg, proto::T_DISCR, o) || iget(o, "nola", 0) != 1)
        return false;
    int64_t port = iget(o, "port", 0), n = iget(o, "n", -1), mx = iget(o, "max", 0);
    if (port < 1 || port > 65535 || mx < 1 || mx > 16 || n < 0 || n > 16)
        return false;
    Host r;
    r.name = sget(o, "name", 64);
    r.id = sget(o, "id", 64);
    r.wire = sget(o, "wire", 64);
    r.port = (int)port;
    r.n = (int)n;
    r.max = (int)mx;
    r.hub = iget(o, "hub", 0) == 1;
    r.ready = iget(o, "ready", 1) == 1;
    if (r.name.empty())
        r.name = "host";
    nonce = iget(o, "nonce", 0);
    h = r;
    return true;
}

bool add_host(std::vector<Host> &v, const Host &h)
{
    for (auto &e : v)
        if ((!h.id.empty() && e.id == h.id) || (e.ip == h.ip && e.port == h.port))
            return false;
    v.push_back(h);
    return true;
}

int pick(const std::vector<Host> &v, const std::vector<std::string> &pref)
{
    for (auto &want : pref)
        if (!want.empty())
            for (size_t i = 0; i < v.size(); ++i)
                if (v[i].addr() == want && !v[i].full())
                    return (int)i;
    int best = -1;
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (v[i].full())
            continue;
        const Host &b = best < 0 ? v[i] : v[(size_t)best];
        if (best < 0 || v[i].name < b.name || (v[i].name == b.name && v[i].addr() < b.addr()))
            best = (int)i;
    }
    return best;
}

bool parse_addr(std::string_view s, std::string &ip, int &port)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    size_t c = s.rfind(':');
    if (c == std::string_view::npos || c == 0 || c + 1 >= s.size())
        return false;
    int p = 0;
    for (char ch : s.substr(c + 1))
    {
        if (ch < '0' || ch > '9')
            return false;
        p = p * 10 + (ch - '0');
        if (p > 65535)
            return false;
    }
    if (p < 1)
        return false;
    ip = std::string(s.substr(0, c));
    port = p;
    return true;
}

std::vector<Target> targets(const std::vector<int> &ports, const std::vector<Target> &extra, bool bcast)
{
    std::vector<Target> t;
    auto add = [&](const std::string &ip, int port) {
        if (ip.empty() || port < 1 || port > 65535)
            return;
        for (auto &e : t)
            if (e.ip == ip && e.port == port)
                return;
        t.push_back({ip, port});
    };
    for (auto &e : extra)
        add(e.ip, e.port);
    for (int p : ports)
    {
        if (bcast)
            add("*", p);
        add("127.0.0.1", p);
    }
    return t;
}

std::vector<Host> run(const std::vector<Target> &t, int wait_ms, std::string *err)
{
    std::vector<Host> found;
    sock::WsaScope wsa;
    if (!wsa.init())
    {
        if (err)
            *err = "WSAStartup failed";
        return found;
    }
    sock::UdpSock s(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (!s)
    {
        if (err)
            *err = fmt("socket failed: WSA %d", WSAGetLastError());
        return found;
    }
    BOOL yes = TRUE;
    setsockopt(s.get(), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&yes), sizeof(yes));
    sock::disable_connreset(s.get());
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s.get(), reinterpret_cast<sockaddr *>(&me), sizeof(me)) != 0)
    {
        if (err)
            *err = fmt("bind failed: WSA %d", WSAGetLastError());
        return found;
    }
    std::vector<uint32_t> bc;
    bc.push_back(INADDR_BROADCAST);
    {
        INTERFACE_INFO ii[32];
        DWORD got = 0;
        if (WSAIoctl(s.get(), SIO_GET_INTERFACE_LIST, nullptr, 0, ii, sizeof(ii), &got, nullptr, nullptr) == 0)
            for (DWORD k = 0; k < got / sizeof(INTERFACE_INFO); ++k)
            {
                if (!(ii[k].iiFlags & IFF_UP) || (ii[k].iiFlags & IFF_LOOPBACK) || !(ii[k].iiFlags & IFF_BROADCAST))
                    continue;
                uint32_t a = ntohl(ii[k].iiAddress.AddressIn.sin_addr.s_addr),
                         m = ntohl(ii[k].iiNetmask.AddressIn.sin_addr.s_addr);
                uint32_t b = a | ~m;
                if (a == 0 || m == 0 || std::find(bc.begin(), bc.end(), b) != bc.end())
                    continue;
                bc.push_back(b);
            }
    }
    std::mt19937_64 rng(std::random_device{}());
    int64_t nonce = (int64_t)(rng() & 0x7fffffffffffULL) + 1;
    std::string pr = probe(nonce);
    auto send_all = [&] {
        for (auto &x : t)
        {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons((u_short)x.port);
            if (x.ip == "*")
            {
                for (uint32_t b : bc)
                {
                    a.sin_addr.s_addr = htonl(b);
                    sendto(s.get(), pr.data(), (int)pr.size(), 0, reinterpret_cast<sockaddr *>(&a), sizeof(a));
                }
                continue;
            }
            if (inet_pton(AF_INET, x.ip.c_str(), &a.sin_addr) != 1)
            {
                addrinfo hints{}, *res = nullptr;
                hints.ai_family = AF_INET;
                hints.ai_socktype = SOCK_DGRAM;
                if (getaddrinfo(x.ip.c_str(), nullptr, &hints, &res) != 0 || !res)
                    continue;
                a.sin_addr = reinterpret_cast<sockaddr_in *>(res->ai_addr)->sin_addr;
                freeaddrinfo(res);
            }
            sendto(s.get(), pr.data(), (int)pr.size(), 0, reinterpret_cast<sockaddr *>(&a), sizeof(a));
        }
    };
    double t0 = clock_s();
    double end = t0 + (wait_ms < 100 ? 100 : wait_ms) / 1000.0;
    double resend = t0 + 0.4;
    send_all();
    std::vector<char> buf(4096);
    while (true)
    {
        double now = clock_s();
        if (now >= end)
            break;
        if (now >= resend)
        {
            send_all();
            resend = now + 0.4;
        }
        double w = std::min(end, resend) - now;
        if (w < 0)
            w = 0;
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(s.get(), &rs);
        timeval tv{};
        tv.tv_sec = (long)w;
        tv.tv_usec = (long)((w - (double)tv.tv_sec) * 1e6);
        int r = select(0, &rs, nullptr, nullptr, &tv);
        if (r <= 0)
            continue;
        sockaddr_in from{};
        int fl = sizeof(from);
        int n = recvfrom(s.get(), buf.data(), (int)buf.size(), 0, reinterpret_cast<sockaddr *>(&from), &fl);
        if (n <= 0)
            continue;
        Host h;
        int64_t rn = 0;
        if (!parse_reply(std::string_view(buf.data(), (size_t)n), h, rn) || rn != nonce)
            continue;
        char ip[INET_ADDRSTRLEN] = {0};
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        h.ip = ip;
        h.ms = (clock_s() - t0) * 1000.0;
        add_host(found, h);
    }
    return found;
}
} // namespace disc
} // namespace s2r
