#pragma once
#include "nola_fs.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace s2m_vault
{
void host_on_load(const std::string &hguid);
// True when <hguid> has a usable NolaMeta envelope: loading it would replace the host's quest log, ledgers and
// timeline wholesale, so nothing later in the load settle can change what the load carries.
bool host_meta_ready(const std::string &hguid);
namespace meta
{
struct EnvWorld;
}
// The world section stored in the NolaMeta envelope of <hguid>. False without a usable envelope.
bool host_saved_world(const std::string &hguid, meta::EnvWorld &out);
// The host's game just began loading <hguid>. host_on_load runs only after the new world is up and the load has
// settled, so until then every tick that acts on a world list (the ground sweep on the looted-container list, the
// artifact hider on the artifact list, the destructible breaker, the mod key-value store) would act on the list of
// the save being left. This puts the stored lists of <hguid> in place at once, except the broken-object list, which
// waits for the new level (host_load_swap_tick) so it never meets the old world. host_on_load later confirms them.
// A load the save module reports as ended without settling, a load of a save with no envelope, and the end of the
// session hand the previous lists back; elapsed time never does.
void host_on_load_begin(const std::string &hguid);
void host_load_swap_tick(double now);
// `fileWriteTime` is the unix write time of the .sav this tick named (0 = unknown, probe the file). A candidate
// written before the load that is now current is a pre-existing file, not a new save, and is rejected.
void host_on_save(const std::string &hguid, double fileWriteTime = 0.0);
void host_set_timeline(const std::string &cid, int kh, bool loadBusy);
// Timebase of the load stamp and of a .sav write time: unix (1970) seconds. The save-watcher staleness guard
// compares both, so neither may use the Windows FILETIME (1601) epoch.
double host_now_unix_sec();
double host_sav_file_time(const std::string &hguid);
void vault_flush_sync();
#ifdef S2M_VAULT_TEST
// Test support: hold the CDC worker thread between taking a batch and committing it (the queued operations are then
// in flight, which vault_flush_sync() still drains). Pass false to release it.
void vault_test_pause_cdc_worker(bool pause);
// Number of CDC worker callbacks that have started so far.
int vault_test_cdc_worker_callbacks();
// The same two controls for the bridge-ledger mirror worker.
void vault_test_pause_cloud_worker(bool pause);
int vault_test_cloud_worker_callbacks();
// Runs the worker start-up again, as module init does, while a worker callback may be live.
void vault_test_restart_workers();
// Counts NolaMeta directory GC runs since the last call (then resets), and how many of them ran without the NolaMeta
// file lock held.
void vault_test_gc_runs(int &runs, int &unlocked);
// Replaces the quickslot parse of a client's own save (nullptr restores the real one).
void vault_test_set_quick_reader(bool (*fn)(const std::string &raw, std::array<std::string, 4> &out));
#endif
// Per-player legacy V1 loadout text, served from the save envelope's shadow record (no sidecar files).
bool host_load_payload(const std::string &hguid, const std::string &ckey, std::string &out, std::string &src);
// SIDs of the items in the worn slots of the remote player on `view`, from the Host's record of that player. False
// when the view has no known player or no record yet; `sids` is then empty.
bool host_peer_worn_sids(int view, std::vector<std::string> &sids);
void host_save_payload(int view, const std::string &hguid, const std::string &ckey, const std::string &payload);
void client_on_host_save_loaded(const std::string &hguid, int hs, int kh);
// Records only the client's loaded-save kh (and bumps its load generation for kh >= 0) without touching vault/stash.
void client_note_loaded_kh(int kh);
// Loaded save kh of the client's current timeline (-1 while unknown); seeds the quest #EV cursor on rejoin.
int client_loaded_kh();
// Monotonic generation bumped on each non-negative client loaded-save kh stamp (re-seeds #EV on same-kh reloads).
uint64_t client_loaded_gen();
void client_push_now(const std::string &why);
bool client_upload_busy();
bool client_restore_pending();
bool client_hydration_busy();
// Client vault restore is applying items (or just settled) — quest item events must stay quiet.
bool restore_suppress_active();
// The mod blobs (";M|<class>|bin|<b64>" records) the next envelope for `hguid` would carry for `ckey`.
std::string host_env_player_mods(const std::string &hguid, const std::string &ckey);
// Timeline-gated snapshot membership (mirrors host_snapshot_envelope) for diagnostics/tests.
bool host_env_player_snapshot(const std::string &hguid, const std::string &ckey, int64_t &moneyOut, int &firstKhOut,
                              int &latestKhOut);
// Writes Host\NolaMeta\nola_<hguid>.sav for the save being queued. `rawBytes` (optional, hasRaw path) pre-indexes the
// world for FastCDC; the game's own enqueue carries none, so the hook passes nullptr/0.
void host_on_enqueue_save(const std::string &hguid, const void *rawBytes, size_t rawLen);
// Entry point of the SaveLoadManager::EnqueueSaveWrite detour: gates (shutdown, game thread, host, descriptor, GUID)
// with a rate-limited log for every refusal, then calls host_on_enqueue_save(guid, nullptr, 0). The enqueue's third
// argument is the write-completion delegate and is never read as bytes.
void host_on_slm_enqueue(const uint8_t *saveDesc, const void *completionDelegate, bool shutDown, bool onGameThread,
                         bool (*readGuid)(const uint8_t *saveDesc, char guid33[33]));
std::string client_cdc_base_hguid();
bool client_prefetched_spawn_input(const std::string &hguid, bool &sameCampaignOut, bool &hasClientPosOut,
                                   double clientPosOut[3]);
// The local player's four quickslot SIDs (an empty string is an empty slot) from the newest record this client
// holds for the current host: its own capture of this host session when it has one, else the record that came with
// the host's world package. False when there is none. Safe to call from any thread.
bool own_quick_for_load(std::array<std::string, 4> &out);
bool client_take_raw_world(std::string_view pkg, std::string &hguidOut, std::string &cidOut, int &hsOut, int &khOut,
                           std::string &apOut, bool &hasPosOut, double hostPosOut[3], std::string &outRaw,
                           std::string &err);
void cloud_restore_on_boot();
void cloud_mirror_file_async(const std::wstring &localRel);

namespace cloud
{
inline bool same_ci(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    return true;
}

inline bool safe_stem(std::wstring_view s)
{
    if (s.empty() || s.size() > 96)
        return false;
    for (wchar_t c : s)
    {
        bool ok =
            (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c == L'-';
        if (!ok)
            return false;
    }
    return true;
}

inline bool local_to_mirror_name(std::wstring_view localRel, std::wstring &outSavName)
{
    outSavName.clear();
    std::wstring norm(localRel);
    for (wchar_t &c : norm)
        if (c == L'/')
            c = L'\\';
    if (same_ci(norm, L"taken.txt"))
    {
        outSavName = L"taken.sav";
        return true;
    }
    if (same_ci(norm, L"art_taken.txt"))
    {
        outSavName = L"art_taken.sav";
        return true;
    }
    if (norm.size() > 10 && same_ci(std::wstring_view(norm).substr(0, 6), L"vault\\") &&
        same_ci(std::wstring_view(norm).substr(norm.size() - 4), L".txt"))
    {
        std::wstring_view stem = std::wstring_view(norm).substr(6, norm.size() - 10);
        if (!safe_stem(stem))
            return false;
        outSavName = L"vault_";
        outSavName.append(stem);
        outSavName += L".sav";
        return true;
    }
    return false;
}

inline bool mirror_name_to_local(std::wstring_view savName, std::wstring &outLocalRel)
{
    outLocalRel.clear();
    if (same_ci(savName, L"taken.sav"))
    {
        outLocalRel = L"taken.txt";
        return true;
    }
    if (same_ci(savName, L"art_taken.sav"))
    {
        outLocalRel = L"art_taken.txt";
        return true;
    }
    if (savName.size() > 10 && same_ci(savName.substr(0, 6), L"vault_") &&
        same_ci(savName.substr(savName.size() - 4), L".sav"))
    {
        std::wstring_view stem = savName.substr(6, savName.size() - 10);
        if (!safe_stem(stem))
            return false;
        outLocalRel = L"vault\\";
        outLocalRel.append(stem);
        outLocalRel += L".txt";
        return true;
    }
    return false;
}

inline bool read_all_bytes(const std::filesystem::path &src, std::string &out)
{
    out.clear();
    std::ifstream in(src, std::ios::binary);
    if (!in)
        return false;
    char buf[65536];
    while (in)
    {
        in.read(buf, sizeof buf);
        std::streamsize got = in.gcount();
        if (got > 0)
            out.append(buf, static_cast<size_t>(got));
    }
    return !in.bad();
}

inline bool atomic_write_bytes(const std::filesystem::path &dst, const std::string &bytes)
{
    return nola::fs::write_atomic(dst, std::string_view(bytes), {.durable = true, .replace = true, .createDirs = true});
}

inline bool mirror_bytes(const std::filesystem::path &mirrorDir, std::wstring_view localRel, const std::string &bytes,
                         const std::optional<std::filesystem::file_time_type> &mtime = std::nullopt)
{
    std::wstring savName;
    if (mirrorDir.empty() || !local_to_mirror_name(localRel, savName))
        return false;
    std::filesystem::path dst = mirrorDir / savName;
    if (!atomic_write_bytes(dst, bytes))
        return false;
    if (mtime.has_value())
    {
        std::error_code setEc;
        std::filesystem::last_write_time(dst, *mtime, setEc);
    }
    return true;
}

inline bool remove_mirror_file(const std::filesystem::path &mirrorDir, std::wstring_view localRel)
{
    std::wstring savName;
    if (mirrorDir.empty() || !local_to_mirror_name(localRel, savName))
        return false;
    std::error_code ec;
    return std::filesystem::remove(mirrorDir / savName, ec) && !ec;
}

inline size_t prune_mirror_vault(const std::filesystem::path &mirrorDir, size_t maxKeep)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (mirrorDir.empty() || !fs::is_directory(mirrorDir, ec))
        return 0;
    struct Entry
    {
        fs::file_time_type mt;
        std::wstring name;
        fs::path path;
    };
    std::vector<Entry> files;
    for (auto it = fs::directory_iterator(mirrorDir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        std::error_code fec;
        if (!it->is_regular_file(fec))
            continue;
        std::wstring nm = it->path().filename().wstring();
        if (nm.size() <= 10 || !same_ci(std::wstring_view(nm).substr(0, 6), L"vault_") ||
            !same_ci(std::wstring_view(nm).substr(nm.size() - 4), L".sav"))
            continue;
        std::wstring_view stem = std::wstring_view(nm).substr(6, nm.size() - 10);
        if (!safe_stem(stem))
            continue;
        if ((stem.size() >= 7 && same_ci(stem.substr(0, 7), L"latest_")) ||
            (stem.size() >= 5 && same_ci(stem.substr(0, 5), L"meta_")) || same_ci(stem, L"shared_stash"))
            continue;
        std::error_code mtEc;
        auto mt = fs::last_write_time(it->path(), mtEc);
        if (mtEc)
            continue;
        files.push_back(Entry{mt, std::move(nm), it->path()});
    }
    if (files.size() <= maxKeep)
        return 0;
    std::sort(files.begin(), files.end(), [](const Entry &a, const Entry &b) {
        if (a.mt != b.mt)
            return a.mt > b.mt;
        return a.name > b.name;
    });
    size_t removed = 0;
    for (size_t i = maxKeep; i < files.size(); ++i)
    {
        std::error_code rmEc;
        if (fs::remove(files[i].path, rmEc) && !rmEc)
            ++removed;
    }
    return removed;
}

inline bool mirror_file(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir,
                        std::wstring_view localRel)
{
    std::wstring savName;
    if (bridgeDir.empty() || mirrorDir.empty() || !local_to_mirror_name(localRel, savName))
        return false;
    std::filesystem::path src = bridgeDir / std::wstring(localRel);
    std::string bytes;
    if (!read_all_bytes(src, bytes))
        return false;
    std::error_code mtEc;
    auto mt = std::filesystem::last_write_time(src, mtEc);
    bool haveMt = !mtEc;
    std::filesystem::path dst = mirrorDir / savName;
    if (!atomic_write_bytes(dst, bytes))
        return false;
    if (haveMt)
    {
        std::error_code setEc;
        std::filesystem::last_write_time(dst, mt, setEc);
    }
    return true;
}

struct PendingOp
{
    bool remove = false;
    bool writeLocal = false;
    uint64_t gen = 0;
    double enqueuedAt = 0.0;
    std::optional<std::string> bytes;
    std::optional<std::filesystem::file_time_type> mtime;
};

struct BatchStats
{
    size_t ok = 0;
    size_t fail = 0;
    size_t pruned = 0;
};

inline BatchStats apply_batch_stats(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir,
                                    const std::unordered_map<std::wstring, PendingOp> &batch, bool doPrune,
                                    size_t maxKeep)
{
    BatchStats st;
    for (const auto &kv : batch)
    {
        std::wstring savName;
        const bool mirrorable = local_to_mirror_name(kv.first, savName);
        if (kv.second.remove)
        {
            remove_mirror_file(mirrorDir, kv.first);
        }
        else if (kv.second.bytes.has_value())
        {
            if (mirrorable)
            {
                if (mirror_bytes(mirrorDir, kv.first, *kv.second.bytes, kv.second.mtime))
                    ++st.ok;
                else
                    ++st.fail;
            }
        }
        else if (mirrorable)
        {
            if (mirror_file(bridgeDir, mirrorDir, kv.first))
                ++st.ok;
            else
                ++st.fail;
        }
    }
    if (doPrune)
        st.pruned = prune_mirror_vault(mirrorDir, maxKeep);
    return st;
}

inline void apply_batch(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir,
                        const std::unordered_map<std::wstring, PendingOp> &batch, bool doPrune, size_t maxKeep)
{
    (void)apply_batch_stats(bridgeDir, mirrorDir, batch, doPrune, maxKeep);
}

inline std::string ascii_rel(const std::wstring &w)
{
    std::string out;
    out.reserve(w.size());
    for (wchar_t c : w)
        out.push_back(c == L'\\' ? '/' : ((c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '?'));
    return out;
}

struct RestoreReport
{
    int restored = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> restoredFiles;
};

inline RestoreReport restore_from_mirror(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir)
{
    namespace fs = std::filesystem;
    RestoreReport rep;
    std::error_code ec;
    if (bridgeDir.empty() || mirrorDir.empty() || !fs::is_directory(mirrorDir, ec))
        return rep;
    for (auto it = fs::directory_iterator(mirrorDir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        std::error_code fec;
        if (!it->is_regular_file(fec))
            continue;
        std::wstring localRel;
        if (!mirror_name_to_local(it->path().filename().wstring(), localRel))
            continue;
        fs::path src = it->path();
        fs::path dst = bridgeDir / localRel;
        std::error_code srcMtEc;
        auto srcMt = fs::last_write_time(src, srcMtEc);
        bool haveSrcMt = !srcMtEc;
        std::error_code dstEc;
        bool dstExists = fs::is_regular_file(dst, dstEc);
        if (dstExists)
        {
            std::error_code dstMtEc, dstSzEc, srcSzEc;
            auto dstMt = fs::last_write_time(dst, dstMtEc);
            const auto dstSize = fs::file_size(dst, dstSzEc);
            const auto srcSize = fs::file_size(src, srcSzEc);
            // A 0-byte destination under a non-empty source is a broken earlier restore: rewrite it even if its mtime
            // is newer.
            const bool dstBroken = dstSzEc || (dstSize == 0 && !srcSzEc && srcSize > 0);
            if (!dstBroken && (!haveSrcMt || dstMtEc || !(srcMt > dstMt)))
            {
                ++rep.skipped;
                continue;
            }
        }
        std::string bytes;
        if (!read_all_bytes(src, bytes) || !atomic_write_bytes(dst, bytes))
        {
            ++rep.failed;
            continue;
        }
        if (haveSrcMt)
        {
            std::error_code setEc;
            fs::last_write_time(dst, srcMt, setEc);
        }
        ++rep.restored;
        rep.restoredFiles.push_back(ascii_rel(localRel));
    }
    return rep;
}

struct MirrorQueue
{
    std::mutex mu;
    std::mutex ioMu;
    std::atomic<bool> accepting{true};
    bool prunePending = false;
    std::unordered_map<std::wstring, PendingOp> pending;

    bool enqueue(const std::filesystem::path &bridgeDir, const std::wstring &localRel, std::optional<std::string> bytes)
    {
        if (localRel.empty() || !accepting.load(std::memory_order_acquire))
            return false;
        std::wstring savName;
        if (!local_to_mirror_name(localRel, savName))
            return false;
        PendingOp op;
        op.bytes = std::move(bytes);
        if (op.bytes.has_value() && !bridgeDir.empty())
        {
            std::error_code ec;
            auto mt = std::filesystem::last_write_time(bridgeDir / localRel, ec);
            if (!ec)
                op.mtime = mt;
        }
        std::lock_guard<std::mutex> lk(mu);
        if (!accepting.load(std::memory_order_acquire))
            return false;
        pending[localRel] = std::move(op);
        return true;
    }

    bool enqueue_prune(const std::vector<std::wstring> &removedRels)
    {
        if (!accepting.load(std::memory_order_acquire))
            return false;
        std::lock_guard<std::mutex> lk(mu);
        if (!accepting.load(std::memory_order_acquire))
            return false;
        for (const auto &rel : removedRels)
        {
            std::wstring savName;
            if (!local_to_mirror_name(rel, savName))
                continue;
            PendingOp op;
            op.remove = true;
            pending[rel] = std::move(op);
        }
        prunePending = true;
        return true;
    }

    size_t drain(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir, size_t maxKeep)
    {
        size_t batches = 0;
        for (;;)
        {
            std::unordered_map<std::wstring, PendingOp> batch;
            bool doPrune = false;
            {
                std::lock_guard<std::mutex> lk(mu);
                if (pending.empty() && !prunePending)
                    break;
                batch.swap(pending);
                doPrune = prunePending;
                prunePending = false;
            }
            if (bridgeDir.empty() || mirrorDir.empty())
                continue;
            std::lock_guard<std::mutex> ioLk(ioMu);
            apply_batch(bridgeDir, mirrorDir, batch, doPrune, maxKeep);
            ++batches;
        }
        return batches;
    }

    RestoreReport restore(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir)
    {
        std::lock_guard<std::mutex> ioLk(ioMu);
        return restore_from_mirror(bridgeDir, mirrorDir);
    }
};
} // namespace cloud
} // namespace s2m_vault
