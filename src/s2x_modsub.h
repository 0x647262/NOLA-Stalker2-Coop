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

// Class tokens (lowercased, one per row) of the `subsystem` rows of a mod_meta.tsv whose mode column is `mode`.
// `mode` is already lowercase; the file's own mode and kind columns are matched case-insensitively.
inline std::vector<std::string> subsystem_tokens_for_mode(std::string_view mod_meta_tsv, std::string_view mode)
{
    std::vector<std::string> out;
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
            if (ncol >= 3 && ascii_lower(trim_ws(cols[0])) == "subsystem" && ascii_lower(trim_ws(cols[2])) == mode)
            {
                std::vector<std::string> toks = parse_deny_list(cols[1]);
                if (toks.size() == 1 && std::find(out.begin(), out.end(), toks[0]) == out.end())
                    out.push_back(std::move(toks[0]));
            }
        }
        if (e == std::string_view::npos)
            break;
        pos = e + 1;
    }
    return out;
}

inline std::vector<std::string> resolve_world_deny_tokens(std::string_view flag_csv, std::string_view mod_meta_tsv)
{
    std::vector<std::string> out = parse_deny_list(flag_csv);
    for (auto &tok : subsystem_tokens_for_mode(mod_meta_tsv, "world"))
        if (std::find(out.begin(), out.end(), tok) == out.end())
            out.push_back(std::move(tok));
    return out;
}

// Classes whose data belongs to the player across campaigns (mode `profile`): saved per player, not per campaign.
// They are per-player subsystems in every other respect.
inline std::vector<std::string> resolve_profile_tokens(std::string_view mod_meta_tsv)
{
    return subsystem_tokens_for_mode(mod_meta_tsv, "profile");
}

void init();
void arm_client_load_guard();
void disarm_client_load_guard();
// Live state of the save-enabled subsystems; while a restore is unverified the restored record stands in for the
// classes it covers.
bool capture_all(std::vector<Entry> &out);
void restore_all(const std::vector<Entry> &saved);
// True while the last restore has not been confirmed or given up.
bool verify_active();
// Game-thread tick after restore_all(): captures the live state, compares it with what was restored, retries the
// load once when `ready` (pawn and world up) and reports a warning when the state still differs.
RestoreVerify::Act verify_tick(bool ready);
void dispatch_mod_event(int sender_pid, std::string_view mod_id, std::string_view key, std::string_view payload);

// True when the class is listed with mode `profile` in mod_meta.tsv.
bool is_profile_scope(std::string_view cls);
// Profile data of one player, one blob per class, kept in SaveGamesNOLA\Client\Profile\<owner>.sav. The caller
// passes the owner key in the `ckey` argument: the platform account (SteamID64, else EOS product user id) or, with
// no account, the install key. Blobs are the raw bytes of the subsystem's DataForSave. profile_store ignores empty
// or oversized blobs and unchanged ones (nothing is rewritten); it never throws.
bool profile_blob(std::string_view ckey, std::string_view cls, std::string &out);
void profile_store(std::string_view ckey, std::string_view cls, std::string_view bytes);
// True when `hash` (entry_blob_id(...).hash) equals a hash the host reported for that class: its current blob or
// one of the last few it had. False for a class the host has not reported.
bool is_host_copy(std::string_view cls, uint64_t hash);
// True once the host has reported at least one hash for that class this session (false for an older host, before
// its report arrives, and for a class it does not report).
bool host_hashes_known(std::string_view cls);
// True when the live blob with this hash was last set by the game's own load event for the class, not by NOLA's
// restore and not by a change the player made. Tracked on clients for a few minutes after the load guard disarms;
// false outside that window.
bool changed_by_game_load(std::string_view cls, uint64_t hash);
} // namespace x0::modsub
