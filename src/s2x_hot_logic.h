#pragma once
#include "nola_parse.h"
#include <cstdint>
#include <cstdio>
#include <tuple>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif

namespace x0::hot::logic
{
    inline std::string trim(std::string s)
    {
        size_t a = s.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) return {};
        size_t b = s.find_last_not_of(" \t\r\n");
        return s.substr(a, b - a + 1);
    }

    inline bool enabled(std::string_view flags)
    {
        if (flags.size() >= 3 && (unsigned char)flags[0] == 0xEF && (unsigned char)flags[1] == 0xBB && (unsigned char)flags[2] == 0xBF)
            flags.remove_prefix(3);
        bool on = false;
        size_t i = 0;
        while (i <= flags.size())
        {
            size_t e = flags.find('\n', i);
            if (e == std::string_view::npos) e = flags.size();
            std::string l = trim(std::string(flags.substr(i, e - i)));
            if (l.rfind("hotreload=", 0) == 0) on = trim(l.substr(10)) != "0";
            i = e + 1;
        }
        return on;
    }

    inline std::wstring copy_name(uint32_t pid, int gen) { return L"hot_" + std::to_wstring(pid) + L"_" + std::to_wstring(gen) + L".dll"; }

    inline bool is_copy_name(std::wstring_view n)
    {
        if (n.size() < 11 || n.substr(0, 4) != L"hot_" || n.substr(n.size() - 4) != L".dll") return false;
        std::wstring_view mid = n.substr(4, n.size() - 8);
        size_t u = mid.find(L'_');
        if (u == std::wstring_view::npos || u == 0 || u + 1 >= mid.size()) return false;
        for (size_t k = 0; k < mid.size(); ++k)
            if (k != u && !std::iswdigit(mid[k])) return false;
        return true;
    }

    struct Kept
    {
        bool ok = false;
        long long seq = 0;
        std::vector<std::string> keys;
    };

    inline std::string pack(long long seq, const std::vector<std::string>& keys)
    {
        std::string s = "v1 " + std::to_string(seq);
        for (auto& k : keys)
            if (!k.empty() && k.find('\n') == std::string::npos)
            {
                s += '\n';
                s += k;
            }
        return s;
    }

    inline Kept unpack(std::string_view s)
    {
        Kept r;
        if (s.substr(0, 3) != "v1 ") return r;
        size_t e = s.find('\n');
        std::string_view head = s.substr(3, e == std::string_view::npos ? std::string_view::npos : e - 3);
        int64_t seq = 0;
        if (head.empty() || head.size() > 18 || head.find_first_not_of("0123456789") != std::string_view::npos || !nola::parse_i64(head, seq)) return r;
        r.seq = seq;
        r.ok = true;
        while (e != std::string_view::npos)
        {
            size_t a = e + 1;
            e = s.find('\n', a);
            std::string_view k = s.substr(a, e == std::string_view::npos ? std::string_view::npos : e - a);
            if (!k.empty()) r.keys.emplace_back(k);
        }
        return r;
    }

    struct QiX
    {
        bool based = false;
        std::vector<std::tuple<std::string, double, int>> sent;
        std::vector<std::tuple<std::string, bool, double>> out;
    };

    inline bool qix_field_ok(const std::string& s) { return !s.empty() && s.find_first_of("\t\n") == std::string::npos; }

    inline std::string qix_num(double d)
    {
        char b[40];
        std::snprintf(b, sizeof b, "%.17g", d);
        return b;
    }

    inline std::string qix_pack(const QiX& x)
    {
        std::vector<std::string> l;
        l.push_back(x.based ? "B\t1" : "B\t0");
        for (auto& [sid, at, n] : x.sent)
            if (qix_field_ok(sid)) l.push_back("S\t" + sid + "\t" + qix_num(at) + "\t" + std::to_string(n));
        for (auto& [e, has, t] : x.out)
            if (qix_field_ok(e)) l.push_back("O\t" + e + "\t" + (has ? qix_num(t) : std::string("-")));
        return pack(0, l);
    }

    inline std::vector<std::string> qix_split(const std::string& s)
    {
        std::vector<std::string> p;
        size_t a = 0;
        for (;;)
        {
            size_t e = s.find('\t', a);
            p.push_back(s.substr(a, e == std::string::npos ? std::string::npos : e - a));
            if (e == std::string::npos) return p;
            a = e + 1;
        }
    }

    inline QiX qix_unpack(std::string_view s, bool& ok)
    {
        QiX x;
        Kept k = unpack(s);
        ok = k.ok;
        for (auto& l : k.keys)
        {
            auto p = qix_split(l);
            if (p[0] == "B" && p.size() == 2) x.based = p[1] == "1";
            else if (p[0] == "S" && p.size() == 4)
            {
                double at = 0.0;
                int32_t n = 0;
                if (nola::parse_f64(p[2], at) && nola::parse_i32(p[3], n)) x.sent.emplace_back(p[1], at, n);
            }
            else if (p[0] == "O" && p.size() == 3)
            {
                if (p[2] == "-") x.out.emplace_back(p[1], false, 0.0);
                else
                {
                    double t = 0.0;
                    if (nola::parse_f64(p[2], t)) x.out.emplace_back(p[1], true, t);
                }
            }
        }
        return x;
    }

    template <class M> std::vector<std::string> keys_of(const M& m, const std::string& pre = {})
    {
        std::vector<std::string> o;
        for (auto& kv : m) o.push_back(pre + kv.first);
        return o;
    }

    inline std::string env_name(const char* name) { return std::string("NOLA_HOT_") + name; }

    inline std::string env_get(const std::string& n)
    {
        unsigned long sz = ::GetEnvironmentVariableA(n.c_str(), nullptr, 0);
        if (sz == 0) return {};
        std::string o(sz, '\0');
        unsigned long r = ::GetEnvironmentVariableA(n.c_str(), o.data(), sz);
        o.resize(r < sz ? r : 0);
        return o;
    }

    inline long long cur_gen()
    {
        std::string g = env_get(env_name("GEN"));
        int64_t v = 0;
        if (g.empty() || g.size() > 9 || g.find_first_not_of("0123456789") != std::string::npos || !nola::parse_i64(g, v)) return 0;
        return v;
    }

    inline bool slot_matches(const void* at_slot, const void* f, int idx) { return f != nullptr && idx >= 0 && at_slot == f; }

    inline bool keep(const char* name, const std::string& v)
    {
        if (cur_gen() <= 0) return true;
        constexpr size_t kMax = 32000;
        bool whole = v.size() <= kMax;
        std::string c = whole ? v : v.substr(0, v.rfind('\n', kMax));
        ::SetEnvironmentVariableA(env_name(name).c_str(), (std::to_string(cur_gen()) + "\n" + c).c_str());
        return whole;
    }

    inline std::string take(const char* name)
    {
        std::string n = env_name(name);
        std::string o = env_get(n);
        size_t e = o.find('\n');
        if (e == std::string_view::npos || e == 0 || e > 9 || o.find_first_not_of("0123456789") < e) return {};
        int64_t gen = 0;
        if (!nola::parse_i64(std::string_view(o).substr(0, e), gen) || gen >= cur_gen()) return {};
        ::SetEnvironmentVariableA(n.c_str(), nullptr);
        return o.substr(e + 1);
    }
}
