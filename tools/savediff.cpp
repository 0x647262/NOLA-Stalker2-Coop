// Field-by-field diff of two Stalker 2 saves, built on the same parser the co-op layer uses.
//
//   savediff [--oodle <oo2core.dll>] <a> <b>
//   savediff [--oodle <oo2core.dll>] --joiner <joiner> <host>
//
// A file is either a save container (.sav, Oodle) or an already decoded raw (starts with the save version).
// The first form compares every field the parser reads. The second answers what a joiner who loads the host's
// world keeps: per coverage row it shows the joiner's value, the host's value and whether the joiner's record
// restores it or the host save's value stands.
//
// Build and run through tools/savediff.py.
#include "../src/s2m_savefile.h"
#include "../src/s2m_wsplice.h"
#include "../tests/savefile/oodle_codec.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace s2m_savefile;

namespace
{
struct View
{
    std::string path, raw;
    Parsed P;
    Char c;
    const Cont *cont = nullptr;
    std::vector<std::string> sections;
};

auto slurp(const std::string &path, std::string &out) -> bool
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    std::ostringstream s;
    s << f.rdbuf();
    out = s.str();
    return true;
}

auto hex32(uint32_t v) -> std::string
{
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

auto fnv(const std::string &s, size_t lo, size_t hi) -> uint64_t
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = lo; i < hi && i < s.size(); ++i)
        h = (h ^ (uint8_t)s[i]) * 1099511628211ull;
    return h;
}

auto join(const std::vector<std::string> &v, const char *sep = ", ") -> std::string
{
    std::string o;
    for (size_t i = 0; i < v.size(); ++i)
        o += (i ? sep : "") + v[i];
    return o;
}

auto section_names(const std::string &raw, size_t end) -> std::vector<std::string>
{
    std::vector<std::string> out;
    for (size_t p = raw.find("struct F"); p != std::string::npos && p < end; p = raw.find("struct F", p + 1))
    {
        if (p < 2)
            continue;
        uint16_t n;
        std::memcpy(&n, &raw[p - 2], 2);
        if (n < 9 || n > 80 || p + n > end)
            continue;
        bool ok = true;
        for (size_t i = p; i < p + n; ++i)
        {
            const char ch = raw[i];
            ok &= (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' ||
                  ch == ' ';
        }
        if (!ok)
            continue;
        std::string s = raw.substr(p, n);
        if (std::find(out.begin(), out.end(), s) == out.end())
            out.push_back(std::move(s));
    }
    return out;
}

auto load(const std::string &path, const s2m_wsplice::Codec &codec, bool haveCodec, View &v, std::string &err) -> bool
{
    v.path = path;
    std::string file;
    if (!slurp(path, file))
    {
        err = "cannot read " + path;
        return false;
    }
    if (file.size() >= 4 && known_version(u32at(file, 0)))
        v.raw = std::move(file);
    else
    {
        if (!haveCodec)
        {
            err = path + " is a save container: pass --oodle <oo2core dll> or set NOLA_OODLE_DLL";
            return false;
        }
        std::string e;
        if (!s2m_wsplice::decode(file, codec, v.raw, e))
        {
            err = path + ": " + e;
            return false;
        }
    }
    try
    {
        v.P = parse(v.raw, false);
        v.c = character(v.raw, v.P);
        for (const auto &x : v.P.conts)
            if ((kCont | x.idx) == v.P.unit.inv)
                v.cont = &x;
        v.sections = section_names(v.raw, v.P.names.nto);
    }
    catch (const std::exception &x)
    {
        err = path + ": parse: " + x.what();
        return false;
    }
    return true;
}

auto fl(uint32_t bits) -> std::string
{
    float f;
    std::memcpy(&f, &bits, 4);
    char b[32];
    std::snprintf(b, sizeof b, "%g", (double)f);
    return b;
}

auto sid_of(const View &v, uint32_t ref) -> std::string
{
    if (ref == kNone)
        return "-";
    if ((ref & ~kIdx) != kItem)
        return hex32(ref);
    auto it = v.P.itemAt.find(ref & kIdx);
    if (it == v.P.itemAt.end())
        return hex32(ref) + "(gone)";
    const Item &d = v.P.items[it->second];
    return v.P.names.name(1, d.sidT, d.sidI);
}

auto bytes_of(const View &v, std::vector<std::pair<size_t, size_t>> ranges) -> std::string
{
    std::string o;
    for (auto &r : ranges)
        if (r.second > r.first && r.second <= v.raw.size())
            o.append(v.raw, r.first, r.second - r.first);
    return o;
}

// Value of one coverage member, rendered so equal text means equal value.
auto render(const View &v, const std::string &type, const std::string &m) -> std::string
{
    const Unit &u = v.P.unit;
    auto region = [&](std::vector<std::pair<size_t, size_t>> r) {
        std::string b = bytes_of(v, std::move(r));
        char t[64];
        std::snprintf(t, sizeof t, "%zu B #%016llx", b.size(), (unsigned long long)fnv(b, 0, b.size()));
        return std::string(t);
    };
    auto words = [&](const uint32_t *w, size_t n, bool floats) {
        std::string o;
        for (size_t i = 0; i < n; ++i)
            o += (i ? " " : "") + (floats ? fl(w[i]) : hex32(w[i]));
        return o;
    };
    if (type == "Char")
    {
        const Char &c = v.c;
        if (m == "pos")
        {
            uint32_t b[3];
            std::memcpy(b, c.pos, 12);
            return words(b, 3, true);
        }
        if (m == "u148")
            return words(c.u148, 8, true);
        if (m == "inv")
            return hex32(c.inv);
        if (m == "money")
            return std::to_string(c.money);
        if (m == "hand")
            return hex32(c.hand) + " " + sid_of(v, c.hand);
        if (m == "slots")
        {
            std::string o;
            for (auto &s : c.slots)
                if (s.second != kNone)
                    o += (o.empty() ? "" : ", ") + std::to_string(s.first) + "=" + sid_of(v, s.second);
            return o;
        }
        if (m == "slotSids")
            return join(c.slotSids);
        if (m == "quick")
        {
            std::vector<std::string> q;
            for (auto &s : c.quick)
                q.push_back(s.empty() ? "(empty)" : s);
            return join(q);
        }
        if (m == "gw")
            return std::to_string(c.gw);
        if (m == "gh")
            return std::to_string(c.gh);
        if (m == "nArr")
            return std::to_string(c.nArr);
        if (m == "ids")
            return std::to_string(c.ids.size()) + " ids";
        if (m == "items")
        {
            std::vector<std::string> k;
            for (auto &i : c.items)
                k.push_back(i.key());
            std::sort(k.begin(), k.end());
            std::string all = join(k, "\n");
            return std::to_string(k.size()) + " items #" + [&] {
                char t[24];
                std::snprintf(t, sizeof t, "%016llx", (unsigned long long)fnv(all, 0, all.size()));
                return std::string(t);
            }();
        }
    }
    else if (type == "Unit")
    {
        if (m == "sidT,sidI" || m == "sidT" || m == "sidI")
            return v.P.names.name(1, u.sidT, u.sidI);
        if (m == "u148")
            return words(u.u148, 8, true);
        if (m == "hand")
            return words(u.hand, 4, false);
        if (m == "inv")
            return hex32(u.inv);
        if (m == "slotK" || m == "slotV")
        {
            std::string o;
            for (int k = 0; k < 17; ++k)
                o += (k ? " " : "") + (m == "slotK" ? std::to_string(u.slotK[k]) : hex32(u.slotV[k]));
            return o;
        }
    }
    else if (type == "Cont" && v.cont)
    {
        const Cont &x = *v.cont;
        if (m == "money")
            return std::to_string(x.money);
        if (m == "sidT" || m == "sidI")
            return v.P.names.name(1, x.sidT, x.sidI);
        if (m == "arr110")
            return std::to_string(x.arr110.size()) + " refs";
        if (m == "grid")
        {
            std::string s;
            for (auto &g : x.grid)
                s += hex32(g.id) + "@" + std::to_string(g.x) + "," + std::to_string(g.y) + ";";
            char t[64];
            std::snprintf(t, sizeof t, "%zu cells #%016llx", x.grid.size(), (unsigned long long)fnv(s, 0, s.size()));
            return t;
        }
        if (m == "gw")
            return std::to_string(x.gw);
        if (m == "gh")
            return std::to_string(x.gh);
    }
    else if (type == "Region")
    {
        if (m == "unit_head")
            return region({{u.at, u.atPos}, {u.atPos + 12, u.atU148}, {u.atU148 + 32, u.s668}});
        if (m == "stats_2c8")
            return "inside unit_head";
        if (m == "comp668")
            return region({{u.s668, u.e668}});
        if (m == "comp678_head")
            return region({{u.s678, u.atHand}});
        if (m == "comp6a8_head")
            return region({{u.s6a8, u.s6a8 + 4}, {u.e6a8 - 1, u.e6a8}});
        if (m.rfind("comp670", 0) == 0)
            return region({{u.e668, u.s678}, {u.e678, u.s6a8}});
        if (m.rfind("comp6b0", 0) == 0)
            return region({{u.e6a8, u.end}});
    }
    return "?";
}

auto split(const std::string &s) -> std::vector<std::string>
{
    std::vector<std::string> out;
    size_t p = 0;
    while (p <= s.size())
    {
        size_t e = s.find(',', p);
        if (e == std::string::npos)
            e = s.size();
        if (e > p)
            out.push_back(s.substr(p, e - p));
        p = e + 1;
    }
    return out;
}

auto names_total(const Names &n) -> std::string
{
    std::string o;
    for (size_t g = 0; g < n.groups.size(); ++g)
    {
        size_t t = 0;
        for (auto &x : n.groups[g])
            t += x.size();
        o += (g ? ", " : "") + std::string("g") + std::to_string(g) + "=" + std::to_string(t);
    }
    return o;
}

auto line(const char *label, const std::string &a, const std::string &b) -> void
{
    if (a == b)
        std::printf("  same  %-12s %s\n", label, a.c_str());
    else if (a.size() + b.size() < 70)
        std::printf("  DIFF  %-12s A: %s | B: %s\n", label, a.c_str(), b.c_str());
    else
        std::printf("  DIFF  %-12s\n          A: %s\n          B: %s\n", label, a.c_str(), b.c_str());
}

auto region_diff(const char *label, const View &a, size_t alo, size_t ahi, const View &b, size_t blo, size_t bhi)
    -> void
{
    const size_t an = ahi > alo ? ahi - alo : 0, bn = bhi > blo ? bhi - blo : 0;
    const bool same = an == bn && a.raw.compare(alo, an, b.raw, blo, bn) == 0;
    if (same)
    {
        std::printf("  same  %-16s %zu B\n", label, an);
        return;
    }
    std::string off;
    size_t n = 0, shown = 0;
    if (an == bn)
        for (size_t i = 0; i < an; ++i)
            if (a.raw[alo + i] != b.raw[blo + i])
            {
                ++n;
                if (shown < 6)
                    off += (shown++ ? " " : "") + std::to_string(alo + i - a.P.unit.at);
            }
    if (an == bn)
        std::printf("  DIFF  %-16s %zu B, %zu bytes differ, first at unit+%s\n", label, an, n, off.c_str());
    else
        std::printf("  DIFF  %-16s A %zu B, B %zu B\n", label, an, bn);
}

auto diff_two(const View &a, const View &b) -> void
{
    std::printf("A %s\nB %s\n", a.path.c_str(), b.path.c_str());
    std::printf("== container\n");
    line("version", hex32(u32at(a.raw, 0)), hex32(u32at(b.raw, 0)));
    line("raw bytes", std::to_string(a.raw.size()), std::to_string(b.raw.size()));
    line("names total", names_total(a.P.names), names_total(b.P.names));
    line("sections", join(a.sections), join(b.sections));
    {
        std::vector<std::string> onlyA, onlyB;
        for (auto &s : a.sections)
            if (std::find(b.sections.begin(), b.sections.end(), s) == b.sections.end())
                onlyA.push_back(s);
        for (auto &s : b.sections)
            if (std::find(a.sections.begin(), a.sections.end(), s) == a.sections.end())
                onlyB.push_back(s);
        std::printf("  sections only in A: %s | only in B: %s\n", onlyA.empty() ? "-" : join(onlyA).c_str(),
                    onlyB.empty() ? "-" : join(onlyB).c_str());
    }
    std::printf("== player\n");
    for (const char *m : {"pos", "u148", "money", "hand", "slots", "quick", "gw", "gh", "nArr", "inv"})
        line(m, render(a, "Char", m), render(b, "Char", m));
    std::printf("== items\n");
    auto keys = [](const View &v) {
        std::map<std::string, int> k;
        for (auto &i : v.c.items)
            ++k[i.key()];
        return k;
    };
    auto ka = keys(a), kb = keys(b);
    size_t onlyA = 0, onlyB = 0, shown = 0;
    for (auto &kv : ka)
    {
        const int other = kb.count(kv.first) ? kb[kv.first] : 0;
        if (kv.second > other)
        {
            onlyA += (size_t)(kv.second - other);
            if (shown++ < 80)
                std::printf("  - %s x%d\n", kv.first.c_str(), kv.second - other);
        }
    }
    for (auto &kv : kb)
    {
        const int other = ka.count(kv.first) ? ka[kv.first] : 0;
        if (kv.second > other)
        {
            onlyB += (size_t)(kv.second - other);
            if (shown++ < 80)
                std::printf("  + %s x%d\n", kv.first.c_str(), kv.second - other);
        }
    }
    std::printf("  items A %zu, B %zu; only in A %zu, only in B %zu%s\n", a.c.items.size(), b.c.items.size(), onlyA,
                onlyB, shown > 80 ? " (list cut at 80)" : "");
    std::printf("== player unit bytes (offsets are relative to the unit start)\n");
    const Unit &x = a.P.unit, &y = b.P.unit;
    region_diff("head", a, x.at, x.atPos, b, y.at, y.atPos);
    region_diff("position", a, x.atPos, x.atPos + 12, b, y.atPos, y.atPos + 12);
    region_diff("head after pos", a, x.atPos + 12, x.atU148, b, y.atPos + 12, y.atU148);
    region_diff("vitals", a, x.atU148, x.atU148 + 32, b, y.atU148, y.atU148 + 32);
    region_diff("head to comps", a, x.atU148 + 32, x.s668, b, y.atU148 + 32, y.s668);
    region_diff("comp 668", a, x.s668, x.e668, b, y.s668, y.e668);
    region_diff("668..678", a, x.e668, x.s678, b, y.e668, y.s678);
    region_diff("comp 678", a, x.s678, x.e678, b, y.s678, y.e678);
    region_diff("678..6a8", a, x.e678, x.s6a8, b, y.e678, y.s6a8);
    region_diff("comp 6a8", a, x.s6a8, x.e6a8, b, y.s6a8, y.e6a8);
    region_diff("6a8..unit end", a, x.e6a8, x.end, b, y.e6a8, y.end);
}

auto diff_joiner(const View &j, const View &h) -> void
{
    std::printf("joiner %s\nhost   %s\n", j.path.c_str(), h.path.c_str());
    std::printf(
        "A joiner's save, B host's save. After the join the player block is the host's; rows marked\n"
        "record are put back from the joiner's record at runtime, rows marked host keep the host save's value.\n");
    std::vector<std::string> fromRecord, fromHost, same;
    for (const FieldRule &r : coverage())
    {
        const std::string whole = r.members;
        const bool single = std::string(r.type) == "Region" || whole == "sidT,sidI";
        for (const std::string &m : single ? std::vector<std::string>{whole} : split(whole))
        {
            const std::string type = r.type, key = type + "." + m;
            const std::string jv = render(j, type, m), hv = render(h, type, m);
            const bool eq = jv == hv;
            const char *tag = eq ? "same  " : r.owner == Owner::carried ? "RECORD" : "HOST  ";
            if (eq)
                same.push_back(key);
            else if (r.owner == Owner::carried)
                fromRecord.push_back(key);
            else
                fromHost.push_back(key);
            if (eq)
                std::printf("%s %-18s %s\n", tag, key.c_str(), jv.c_str());
            else
                std::printf(
                    "%s %-18s joiner: %s\n                            host:   %s\n                            %s\n",
                    tag, key.c_str(), jv.c_str(), hv.c_str(), r.why);
        }
    }
    std::printf("== summary\n");
    std::printf("  put back from the joiner's record (%zu): %s\n", fromRecord.size(),
                fromRecord.empty() ? "-" : join(fromRecord).c_str());
    std::printf("  come from the host save, joiner's value is lost (%zu): %s\n", fromHost.size(),
                fromHost.empty() ? "-" : join(fromHost).c_str());
    std::printf("  identical in both saves (%zu)\n", same.size());
}

[[noreturn]] void usage()
{
    std::fputs("usage: savediff [--oodle <oo2core.dll>] <a> <b>\n"
               "       savediff [--oodle <oo2core.dll>] --joiner <joiner> <host>\n"
               "a file is a save container (.sav) or a decoded raw; NOLA_OODLE_DLL names the Oodle dll by default\n",
               stderr);
    std::exit(2);
}
} // namespace

auto main(int argc, char **argv) -> int
{
    std::string dll;
    if (const char *e = std::getenv("NOLA_OODLE_DLL"))
        dll = e;
    bool joiner = false;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--oodle" && i + 1 < argc)
            dll = argv[++i];
        else if (a == "--joiner")
            joiner = true;
        else if (a == "-h" || a == "--help" || (a.size() > 1 && a[0] == '-'))
            usage();
        else
            files.push_back(a);
    }
    if (files.size() != 2)
        usage();
    const bool haveCodec = !dll.empty() && oodle_codec::load(dll.c_str());
    if (!dll.empty() && !haveCodec)
        std::fprintf(stderr, "savediff: oodle dll not loaded from %s\n", dll.c_str());
    const s2m_wsplice::Codec codec = oodle_codec::codec();
    g_acceptU21 = true;
    View a, b;
    std::string err;
    if (!load(files[0], codec, haveCodec, a, err) || !load(files[1], codec, haveCodec, b, err))
    {
        std::fprintf(stderr, "savediff: %s\n", err.c_str());
        return 1;
    }
    if (joiner)
        diff_joiner(a, b);
    else
        diff_two(a, b);
    return 0;
}
