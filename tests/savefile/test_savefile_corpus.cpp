// Real-save corpus: parse, strip, quickslot rewrite, container and splice round trips on every .sav in one folder.
//   test_savefile_corpus <oo2core dll> <folder> [max saves]
// Files that are not world saves (settings, campaign index, unknown versions) are listed and skipped.
// Exit 77 when the folder holds no usable world save.
#include "../../src/s2m_savefile.h"
#include "../../src/s2m_strip.h"
#include "../../src/s2m_wsplice.h"
#include "oodle_codec.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace s2m_savefile;

namespace
{
int g_n = 0, g_ok = 0;
auto rd(const fs::path &p) -> std::string
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}
auto check(bool c, const std::string &what) -> void
{
    ++g_n;
    if (c)
        ++g_ok;
    std::printf("%s %s\n", c ? "ok  " : "FAIL", what.c_str());
    std::fflush(stdout);
}

struct Save
{
    std::string name, raw;
};

// A codec whose "compressed" stream is the raw bytes, to feed run_raw a world without the Oodle cost.
auto plain_codec() -> s2m_wsplice::Codec
{
    s2m_wsplice::Codec c;
    c.dec = [](const std::string &st, uint32_t, std::string &raw, std::string &) -> bool {
        raw = st;
        return true;
    };
    c.enc = [](const std::string &raw, std::string &st, std::string &) -> bool {
        st = raw;
        return true;
    };
    return c;
}

auto same_but_quick(const std::string &a, const std::string &b, std::string &why) -> bool
{
    Char ca = character(a, parse(a, false)), cb = character(b, parse(b, false));
    for (int k = 0; k < 4; ++k)
        cb.quick[k] = ca.quick[k];
    return same_char(ca, cb, why);
}

auto check_save(const Save &s, const s2m_wsplice::Codec &oodle) -> void
{
    const std::string &nm = s.name;
    const std::string &raw = s.raw;
    Parsed P;
    Char c;
    try
    {
        P = parse(raw, false);
        c = character(raw, P);
    }
    catch (const std::exception &e)
    {
        check(false, nm + " parse: " + e.what());
        return;
    }
    std::array<std::string, 4> q;
    const bool quickOk = read_quick(raw, q);
    check(quickOk && q[0] == c.quick[0] && q[1] == c.quick[1] && q[2] == c.quick[2] && q[3] == c.quick[3],
          nm + " read_quick agrees with character(): " + q[0] + "," + q[1] + "," + q[2] + "," + q[3] + ", money " +
              std::to_string(c.money) + ", items " + std::to_string(c.items.size()));
    {
        Report rep;
        check(splice(raw, raw, Opt{}, rep) == raw, nm + " self-splice is byte-identical");
    }
    {
        s2m_strip::Report rep;
        std::string err;
        int rc = s2m_strip::strip(raw, rep, err);
        check(rc == s2m_strip::kOk, nm + " strip rc " + std::to_string(rc) + " " + err);
        if (rc == s2m_strip::kOk)
        {
            s2m_strip::Report r2;
            std::string e2;
            const int rc2 = s2m_strip::strip(rep.raw, r2, e2);
            bool idem = rc2 == s2m_strip::kOk && r2.raw == rep.raw && r2.fixTotal == 0;
            for (uint32_t r : r2.removed)
                idem &= r == 0;
            check(idem, nm + " stripped save strips to itself " + e2);
            Char sc = character(rep.raw, parse(rep.raw, false));
            check(sc.money == c.money && sc.items.size() == c.items.size() && sc.quick[0] == c.quick[0],
                  nm + " strip keeps money, item count and quickslots");
        }
    }
    {
        // Quickslot rewrite: same slots change nothing; a probe sid grows the name table, the original slots
        // written back restore the player block.
        std::string work = raw, why;
        bool ok = patch_quick(work, P, {q[0], q[1], q[2], q[3]}, why);
        check(ok && why == "unchanged" && work == raw, nm + " patch_quick with its own slots is a no-op: " + why);
        const std::array<std::string, 4> probe = {q[1], "", "NolaCorpusProbeSid", q[0]};
        ok = patch_quick(work, P, probe, why);
        std::array<std::string, 4> back;
        check(ok && why == "patched" && read_quick(work, back) && back == probe,
              nm + " patch_quick writes a probe: " + why);
        std::string w2;
        check(ok && same_but_quick(raw, work, w2), nm + " patch_quick leaves the rest of the character alone: " + w2);
        Parsed P2 = parse(work, false);
        size_t moved = 0, outside = 0;
        for (size_t i = 0; i < P.names.nto; ++i)
            if (work[i] != raw[i])
            {
                ++moved;
                outside += i < P.unit.s6a8 + 4 || i >= P.unit.s6a8 + 16;
            }
        check(P2.names.nto == P.names.nto && moved > 0 && outside == 0,
              nm + " only quickslot sid bytes moved before the name table");
        const std::array<std::string, 4> own = {q[0], q[1], q[2], q[3]};
        ok = ok && patch_quick(work, P2, own, why);
        check(ok && read_quick(work, back) && back == own, nm + " writing the original slots back reads back: " + why);
        size_t diff = 0;
        for (size_t i = 0; i < P.names.nto; ++i)
            diff += work[i] != raw[i];
        check(diff == 0, nm + " restored save matches the original before the name table");
        auto e = s2m_wsplice::encode_expected(work, oodle);
        check(e.has_value() && s2m_wsplice::decode_expected(*e, oodle) == work,
              nm + " rewritten save survives an Oodle encode and decode");
    }
}

auto check_pair(const Save &host, const Save &donor) -> void
{
    const std::string nm = donor.name + " into " + host.name;
    if (u32at(host.raw, 0) != u32at(donor.raw, 0))
    {
        std::printf("info %s: save versions differ, pair skipped\n", nm.c_str());
        return;
    }
    const s2m_wsplice::Codec plain = plain_codec();
    const std::string world = file_wrap(host.raw, (uint32_t)host.raw.size());
    {
        s2m_wsplice::Opt o;
        s2m_wsplice::Out out;
        std::string raw, err;
        const bool ok = s2m_wsplice::run_raw(donor.raw, world, plain, o, false, out, raw, err);
        check(ok, nm + " splice, strip and character check: " + err);
    }
    {
        s2m_wsplice::Opt o;
        o.hasQuick = true;
        std::array<std::string, 4> dq;
        if (!read_quick(donor.raw, dq))
            dq = {"", "", "", ""};
        o.quick = dq;
        s2m_wsplice::Out out;
        std::string raw, err;
        const bool ok = s2m_wsplice::run_raw(donor.raw, world, plain, o, true, out, raw, err);
        std::array<std::string, 4> got;
        check(ok && out.quickAct != "fail" && read_quick(raw, got) && got == dq,
              nm + " host-player load takes the donor's quickslots: " + out.quickAct + " " + out.quickWhy + " " + err);
    }
}
} // namespace

auto main(int argc, char **argv) -> int
{
    if (argc < 3)
    {
        std::printf("usage: test_savefile_corpus <oo2core dll> <folder> [max saves]\n");
        return 2;
    }
    if (!oodle_codec::load(argv[1]))
    {
        std::printf("FAIL oo2core not loaded from %s\n", argv[1]);
        return 1;
    }
    const size_t maxSaves = argc > 3 ? (size_t)std::strtoull(argv[3], nullptr, 10) : 40;
    g_acceptU21 = true;
    const auto oodle = oodle_codec::codec();
    std::vector<fs::path> files;
    std::error_code ec;
    for (auto &e : fs::directory_iterator(argv[2], ec))
        if (e.is_regular_file() && e.path().extension() == ".sav")
            files.push_back(e.path());
    std::sort(files.begin(), files.end());
    std::vector<Save> saves;
    for (auto &p : files)
    {
        std::string raw, err;
        const std::string name = p.filename().string();
        if (saves.size() >= maxSaves)
        {
            std::printf("info %s: past the %zu save cap, not read\n", name.c_str(), maxSaves);
            continue;
        }
        if (!s2m_wsplice::decode(rd(p), oodle, raw, err))
        {
            std::printf("info %s: not a world save container (%s), skipped\n", name.c_str(), err.c_str());
            continue;
        }
        saves.push_back({name, std::move(raw)});
    }
    if (saves.empty())
    {
        std::printf("SKIP no world saves under %s\n", argv[2]);
        return 77;
    }
    for (const Save &s : saves)
        check_save(s, oodle);
    for (size_t i = 0; i < std::max<size_t>(1, saves.size() - 1); ++i)
        check_pair(saves[i], saves[(i + 1) % saves.size()]);
    std::printf("%s %d/%d (%zu saves)\n", g_ok == g_n ? "PASS" : "FAIL", g_ok, g_n, saves.size());
    return g_ok == g_n ? 0 : 1;
}
