// Fuzz target for the overlay merge and pak-metadata parsers in s2x_overlay_logic.h.
// Replay mode (FUZZ_REPLAY) runs --selftest, a bounded random stress pass, and each corpus file.
#include "../../src/s2x_overlay_logic.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace x0::overlay;

constexpr size_t kMaxInput = 64u * 1024u;

// Splits the payload at an offset chosen by its first byte, so one input drives two merges.
void split2(std::string_view in, std::string_view &a, std::string_view &b)
{
    const size_t at = in.empty() ? 0 : (static_cast<uint8_t>(in[0]) * (in.size() / 256 + 1)) % (in.size() + 1);
    a = in.substr(0, at);
    b = in.substr(at);
}

void op_pak_meta(std::string_view in)
{
    std::string_view a, b;
    split2(in, a, b);
    const PakMeta pm = parse_nola_pak_meta(a);
    const ModPakMeta mm = parse_nola_mod_pak_meta(b);
    (void)pm;
    (void)parse_pack_manifest_quest_sha16(a);
    (void)mod_pak_stale_why(mm, b, 2, a);
}

void op_paths(std::string_view in)
{
    std::string_view a, b;
    split2(in, a, b);
    std::vector<PakEntry> entries;
    size_t start = 0;
    for (size_t i = 0; i <= in.size() && entries.size() < 256; ++i)
    {
        if (i == in.size() || in[i] == '\n')
        {
            PakEntry e;
            e.relpath = std::string(in.substr(start, i - start));
            e.size = i - start;
            entries.push_back(std::move(e));
            start = i + 1;
        }
    }
    (void)compute_pak_sig(entries);
    (void)normalize_relpath(a);
    (void)is_safe_table_name(a);
    (void)is_denied(a);
    (void)is_pak_patch_name(a);
    (void)pak_mount_less(a, b);
    (void)strip_rel_prefix(a);
    (void)is_nola_pak_meta_path(a);
    (void)is_nola_mod_pak_meta_path(a);
    (void)is_item_proto_cfg_path(a);
    std::string mod, file;
    (void)extract_pak_nola_target(a, b, mod, file);
}

void op_apply(std::string_view in, uint8_t sel)
{
    static constexpr std::string_view kNames[] = {"weapons_main.tsv", "s2u_drop.tsv",     "pup_actions.tsv",
                                                  "flags.tsv",        "qmute_client.txt", "loot_sids.tsv",
                                                  "s2u_contk.tsv",    "unknown.tsv"};
    std::string_view a, b;
    split2(in, a, b);
    std::string out;
    (void)apply_overlay(kNames[sel % 8], a, b, out);
}

void op_merge(std::string_view in, uint8_t sel)
{
    std::string_view a, b;
    split2(in, a, b);
    const bool header = (sel & 0x80) != 0;
    switch (sel % 6)
    {
    case 0:
        (void)merge_keyed_tsv(a, b, 1, header);
        break;
    case 1:
        (void)merge_keyed_tsv(a, b, 2, header);
        break;
    case 2:
        (void)merge_d1_eav(a, b);
        break;
    case 3:
        (void)merge_line_set(a, b);
        break;
    case 4:
        (void)merge_append_indexed(a, b);
        break;
    default:
        (void)merge_full_replace(a, b);
        break;
    }
}

void op_det_cfg(std::string_view in)
{
    std::string_view a, b;
    split2(in, a, b);
    std::vector<DetCfgOv> acc;
    parse_det_cfg(a, acc);
    det_cfg_apply(acc, b);
}

int fuzz_one(const uint8_t *data, size_t size)
{
    if (size == 0 || size > kMaxInput)
        return 0;
    const uint8_t mode = data[0];
    const std::string_view in(reinterpret_cast<const char *>(data + 1), size - 1);
    try
    {
        switch (mode % 5)
        {
        case 0:
            op_pak_meta(in);
            break;
        case 1:
            op_paths(in);
            break;
        case 2:
            op_apply(in, static_cast<uint8_t>(mode >> 3));
            break;
        case 3:
            op_merge(in, static_cast<uint8_t>(mode >> 3));
            break;
        default:
            op_det_cfg(in);
            break;
        }
    }
    catch (const std::exception &)
    {
    }
    return 0;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return fuzz_one(data, size);
}

#ifdef FUZZ_REPLAY
static bool replay_file(const std::filesystem::path &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    fuzz_one(reinterpret_cast<const uint8_t *>(b.data()), b.size());
    return true;
}

static int selftest()
{
    int bad = 0;
    auto check = [&](bool ok, const char *name) {
        std::printf("%s overlay %s\n", ok ? "PASS" : "FAIL", name);
        if (!ok)
            ++bad;
    };

    check(is_safe_table_name("weapons_main.tsv"), "plain table name accepted");
    check(!is_safe_table_name("../escape.tsv"), "parent-directory table name rejected");
    check(!is_safe_table_name("sub/dir.tsv"), "nested table name rejected");

    const std::string base = "a\t1\nb\t2\n";
    const std::string patch = "b\t3\n";
    const std::string merged = merge_keyed_tsv(base, patch, 1, false);
    check(merged.find("b\t3") != std::string::npos && merged.find("b\t2") == std::string::npos &&
              merged.find("a\t1") != std::string::npos,
          "keyed patch replaces matching row and keeps others");

    std::string out;
    check(!apply_overlay("flags.tsv", base, patch, out) && out == base, "deny-listed core table not merged");

    std::mt19937 rng(0x0f1au);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> len(0, 256);
    for (int i = 0; i < 1000; ++i)
    {
        std::string in;
        in.push_back(static_cast<char>(i % 256));
        const int n = len(rng);
        for (int k = 0; k < n; ++k)
            in.push_back(static_cast<char>(byte(rng)));
        fuzz_one(reinterpret_cast<const uint8_t *>(in.data()), in.size());
    }
    std::printf("PASS overlay stress 1000 random inputs\n");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--selftest") == 0)
        return selftest();
    int n = 0;
    for (int i = 1; i < argc; ++i)
    {
        std::filesystem::path a(argv[i]);
        std::error_code ec;
        if (std::filesystem::is_directory(a, ec))
        {
            for (auto &e : std::filesystem::directory_iterator(a))
                if (e.is_regular_file())
                {
                    if (!replay_file(e.path()))
                    {
                        std::printf("FAIL cannot read %s\n", e.path().string().c_str());
                        return 1;
                    }
                    ++n;
                }
        }
        else if (!replay_file(a))
        {
            std::printf("FAIL cannot read %s\n", argv[i]);
            return 1;
        }
        else
            ++n;
    }
    if (n == 0)
    {
        std::printf("FAIL no inputs\n");
        return 1;
    }
    std::printf("PASS replayed %d inputs without a crash\n", n);
    return 0;
}
#endif
