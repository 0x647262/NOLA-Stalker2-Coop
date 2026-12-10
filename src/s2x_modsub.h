#pragma once
#include "s2x_modsub_logic.h"
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x0::modsub
{
inline constexpr const char kDefaultVaultModSubDeny[] =
    "PIR_ModWorldSubSystem_Main_C,PIR_ModWorldSubSystem_StashRework_C";

inline std::vector<std::string> resolve_world_deny_tokens(std::string_view flag_csv, std::string_view mod_meta_tsv)
{
    std::vector<std::string> out = parse_deny_list(flag_csv);
    auto has_tok = [&](const std::string &tok) { return std::find(out.begin(), out.end(), tok) != out.end(); };
    size_t pos = 0;
    while (pos <= mod_meta_tsv.size())
    {
        size_t e = mod_meta_tsv.find('\n', pos);
        std::string_view line =
            (e == std::string_view::npos) ? mod_meta_tsv.substr(pos) : mod_meta_tsv.substr(pos, e - pos);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (!line.empty() && line.front() != '#')
        {
            std::string_view cols[4];
            int ncol = 0;
            size_t fp = 0;
            while (fp <= line.size() && ncol < 4)
            {
                size_t te = line.find('\t', fp);
                cols[ncol++] = (te == std::string_view::npos) ? line.substr(fp) : line.substr(fp, te - fp);
                if (te == std::string_view::npos)
                    break;
                fp = te + 1;
            }
            auto trim_ws = [](std::string_view sv) {
                while (!sv.empty() && static_cast<unsigned char>(sv.front()) <= 0x20)
                    sv.remove_prefix(1);
                while (!sv.empty() && static_cast<unsigned char>(sv.back()) <= 0x20)
                    sv.remove_suffix(1);
                return sv;
            };
            if (ncol >= 3 && ascii_lower(trim_ws(cols[0])) == "subsystem")
            {
                std::vector<std::string> toks = parse_deny_list(cols[1]);
                std::string mode = ascii_lower(trim_ws(cols[2]));
                if (mode == "world" && toks.size() == 1 && !has_tok(toks[0]))
                    out.push_back(std::move(toks[0]));
            }
        }
        if (e == std::string_view::npos)
            break;
        pos = e + 1;
    }
    return out;
}

void init();
void arm_client_load_guard();
void disarm_client_load_guard();
bool capture_all(std::vector<Entry> &out);
void restore_all(const std::vector<Entry> &saved);
void dispatch_mod_event(int sender_pid, std::string_view mod_id, std::string_view key, std::string_view payload);
} // namespace x0::modsub
