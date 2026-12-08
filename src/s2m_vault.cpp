#include "s2m_vault.h"
#include "s2m_quest.h"
#include "s2m_save.h"
#include "s2x.h"
#include "s2x_istate.h"
#include "s2x_istate_nat.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

extern "C" bool s2n_join_api_unequip(uint64_t pawn, int slot, std::string* err);
extern "C" bool s2n_join_api_equip(uint64_t pawn, const std::string* sid, int slot, std::string* err);
extern "C" bool s2n_join_api_equip_uid(uint64_t pawn, uint32_t uid, int slot, std::string* err);
extern "C" bool s2m_items_open_stash(uintptr_t* outCtr, uint64_t* outWidget);
extern "C" bool s2m_items_refresh_widget(uint64_t widgetAddr);

namespace s2m_vault
{
namespace
{
    constexpr size_t kChunk = 200;
    constexpr int kMaxChunks = 512;
    constexpr double kKickGap = 0.35;
    constexpr double kTxTimeout = 25.0;
    constexpr double kLockHbTimeout = 5.0;
    constexpr double kLockCommitTimeout = 25.0;
    constexpr double kPeriodicGap = 30.0;
    constexpr size_t kMaxKeepFiles = 60;

    x0::Flag F_on("hostinvsave");
    x0::Flag F_stash("sharedstash");

    bool enabled() { return F_on.i() == 1; }
    bool stash_on() { return F_stash.i() == 1; }

    std::wstring wide(const std::string& s)
    {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        if (n <= 0) return {};
        std::wstring w((size_t)n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
        return w;
    }

    bool tok_ok(const std::string& s, size_t maxLen = 64)
    {
        if (s.empty() || s.size() > maxLen) return false;
        for (char c : s)
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-')) return false;
        return true;
    }

    std::string sub8(const std::string& s) { return s.size() <= 8 ? s : s.substr(0, 8); }

    std::vector<std::string> split(std::string_view s, char sep)
    {
        std::vector<std::string> out;
        size_t p = 0;
        while (true)
        {
            size_t e = s.find(sep, p);
            if (e == std::string_view::npos) { out.emplace_back(s.substr(p)); break; }
            out.emplace_back(s.substr(p, e - p));
            p = e + 1;
        }
        return out;
    }

    std::vector<std::string> chunk_str(const std::string& data)
    {
        std::vector<std::string> c;
        if (data.empty()) { c.push_back(""); return c; }
        for (size_t i = 0; i < data.size(); i += kChunk)
            c.push_back(data.substr(i, std::min(kChunk, data.size() - i)));
        return c;
    }

    int count_recs(const std::string& payload)
    {
        int n = 0;
        for (char c : payload) if (c == ';') ++n;
        return n;
    }

    bool is_intrinsic_sid(const std::string& sid)
    {
        if (sid.empty()) return true;
        static const std::unordered_set<std::string> kIntr = {
            "Bolt", "Item_Bolt", "GunKnife", "Knife", "PlayerKnife",
            "PDA", "PlayerPDA", "Flashlight", "PlayerFlashlight",
            "Guitar", "PlayerGuitar", "GunPM_SP"
        };
        if (kIntr.count(sid) > 0) return true;
        if (sid.size() >= 6 && sid.compare(0, 6, "Quest_") == 0) return true;
        return false;
    }

    bool is_protected_item(uint32_t uid, const std::string& sid)
    {
        if (is_intrinsic_sid(sid)) return true;
        if (uid != 0 && uid < 0xfffffff0u && s2x_isn::is_quest_item(uid)) return true;
        if (s2m_quest::is_quest_item(sid)) return true;
        return false;
    }

    x0::Ref local_pawn()
    {
        x0::Ref pc = x0::first_of(L"PC");
        if (!pc) pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (pc && x0::prop<x0::Ref>(pc, "Pawn", pw) && pw.valid()) return pw;
        pw = x0::first_of(L"BP_Stalker2Character_C");
        return pw.valid() ? pw : x0::Ref{};
    }

    bool close_loot_ui()
    {
        x0::Ref pw = local_pawn();
        if (pw && x0::call0(pw, L"CloseLootMenu")) return true;
        x0::Ref pc = x0::first_of(L"PlayerController");
        if (!pc) pc = x0::first_of(L"PC");
        return pc && x0::call0(pc, L"CloseLootMenu");
    }

    bool get_money(const x0::Ref& pw, long long& out)
    {
        if (!pw) return false;
        x0::Call c(pw, L"GetMoney");
        if (!c.run()) return false;
        out = (long long)std::llround((double)c.rf());
        return true;
    }

    bool mod_money(const x0::Ref& pw, long long delta)
    {
        if (!pw) return false;
        if (delta == 0) return true;
        x0::Call c(pw, L"ModifyMoney");
        c.i(L"Delta", delta);
        return c.run();
    }

    bool get_hp(const x0::Ref& pw, int& out)
    {
        if (!pw) return false;
        x0::Call c(pw, L"GetHP");
        if (!c.run()) return false;
        out = (int)std::lround((double)c.rf());
        return true;
    }

    std::wstring vault_dir()
    {
        std::wstring d = x0::bridge_dir() + L"vault\\";
        CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }

    void prune_vault(const std::wstring& dir)
    {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((dir + L"*.txt").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        std::vector<std::pair<ULONGLONG, std::wstring>> files;
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring nm = fd.cFileName;
            if (nm.rfind(L"latest_", 0) == 0 || nm == L"shared_stash.txt") continue;
            ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            files.push_back({mt, nm});
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (files.size() <= kMaxKeepFiles + 20) return;
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = kMaxKeepFiles; i < files.size(); ++i)
            DeleteFileW((dir + files[i].second).c_str());
    }

    // -------------------------------------------------------------------------
    // Shared Stash container capture & apply (full IState)
    // -------------------------------------------------------------------------
    bool stash_capture(uintptr_t ctr, std::string& payload)
    {
        payload.clear();
        if (!ctr || !s2x_isn::ready()) return false;
        std::vector<s2x_is::Inst> insts;
        if (!s2x_isn::list(ctr, false, true, insts)) return false;
        std::vector<std::string> recs;
        recs.reserve(insts.size());
        for (const auto& it : insts)
        {
            if (it.n <= 0 || it.st.sid.empty()) continue;
            if (it.uid != 0 && it.uid < 0xfffffff0u && s2x_isn::is_quest_item(it.uid)) continue;
            recs.push_back(std::to_string(it.n) + "|" + s2x_is::encSid(it.st));
        }
        std::sort(recs.begin(), recs.end());
        std::string out = "S1";
        for (const auto& r : recs) { out += ';'; out += r; }
        payload = std::move(out);
        return true;
    }

    bool stash_apply(uintptr_t ctr, uint64_t widgetAddr, const std::string& payload, const char* who, uint64_t ver)
    {
        if (!ctr || !s2x_isn::ready() || payload.rfind("S1", 0) != 0) return false;
        auto recs = split(payload, ';');
        if (recs.empty() || recs[0] != "S1") return false;

        std::vector<std::pair<long long, s2x_is::IState>> want;
        for (size_t i = 1; i < recs.size(); ++i)
        {
            if (recs[i].empty()) continue;
            auto f = split(recs[i], '|');
            if (f.size() < 2) continue;
            long long n = std::strtoll(f[0].c_str(), nullptr, 10);
            s2x_is::IState st;
            if (n > 0 && s2x_is::decSid(f[1], st) && !st.sid.empty())
                want.push_back({n, std::move(st)});
        }

        std::vector<s2x_is::Inst> cur;
        int wiped = 0, keptQ = 0, created = 0, fail = 0;
        if (s2x_isn::list(ctr, false, false, cur))
        {
            for (const auto& it : cur)
            {
                if (it.n <= 0) continue;
                if (it.uid != 0 && it.uid < 0xfffffff0u && s2x_isn::is_quest_item(it.uid)) { ++keptQ; continue; }
                long long done = 0;
                if (s2x_isn::remove(ctr, it.uid, it.n, done) && done > 0) ++wiped;
            }
        }
        for (const auto& w : want)
        {
            uint32_t uid = 0;
            if (s2x_isn::create(ctr, w.second, w.first, uid)) ++created;
            else ++fail;
        }
        if (widgetAddr) s2m_items_refresh_widget(widgetAddr);
        x0::logf("NOLA stash (%s): applied shared stash ver=%llu (wiped=%d kept_q=%d created=%d fail=%d)",
                 who, (unsigned long long)ver, wiped, keptQ, created, fail);
        return true;
    }

    // -------------------------------------------------------------------------
    // Host state
    // -------------------------------------------------------------------------
    struct HostView
    {
        // Incoming inventory upload (#VB S)
        bool rxOn = false;
        uint64_t rxSeq = 0;
        std::string rxGuid, rxCkey;
        int rxTot = 0, rxGot = 0;
        std::vector<std::string> rxChunks;
        std::vector<uint8_t> rxHave;
        int rxLastAck = -1;
        double rxAckUntil = 0;
        double rxAt = 0;

        // Outgoing inventory restore (#VA R / E)
        bool txOn = false;
        bool txEmpty = false;
        uint64_t txSeq = 0;
        std::string txGuid, txSrc;
        std::vector<std::string> txChunks;
        int txIdx = 0;
        double txAt = 0;
        double txKickAt = 0;

        // Outgoing inventory snapshot request (#VA Q)
        bool askOn = false;
        uint64_t askSeq = 0;
        std::string askGuid;
        double askAt = 0;
        double periodicAt = 0;

        // Shared stash per-view sync (#VA SR / TA / SE, #VB TK / TS / SP)
        uint64_t stClientVer = 0;
        bool stTxOn = false;
        uint64_t stTxVer = 0;
        std::vector<std::string> stTxChunks;
        int stTxIdx = 0;
        double stTxAt = 0;
        double stTxKickAt = 0;
        uint64_t stSeSeq = 0;
        uint64_t stSeVer = 0;
        double stSeUntil = 0;
        uint64_t stSpLogSeq = 0;
        double stSpLogAt = 0;

        bool stRxOn = false;
        uint64_t stRxSeq = 0;
        uint64_t stRxDoneVer = 0;
        int stRxTot = 0, stRxGot = 0;
        std::vector<std::string> stRxChunks;
        std::vector<uint8_t> stRxHave;
        int stRxLastAck = -1;
        double stRxAckUntil = 0;
        double stRxAt = 0;

        // Shared stash lock claim state (#SC)
        int scMode = 0;
        uint64_t scSeq = 0;
        uint64_t scCver = 0;
        double scAt = 0;
        double stDenyLogAt = -1e9;
    };

    struct HostStash
    {
        uint64_t ver = 0;
        uint64_t hostAppliedVer = 0;
        std::string payload;
        bool isOpen = false;
        std::string openSnap, liveSnap;
        double lastPollAt = 0;

        // Authoritative 1-at-a-time lock (#SS)
        int lockHolder = -1;       // -1 free, 0 host, >0 client pid
        int lockView = -1;         // view index if client holds, -1 otherwise
        int lockState = 0;         // 0 free, 1 open, 2 committing
        uint64_t lockCommitSeq = 0;
        double lockAt = 0;
        double lockHbAt = 0;
        double hostBlockToastAt = -1e9;
        int hostBlockedOpens = 0;
    };

    struct HostState
    {
        std::string curGuid = "latest";
        uint64_t nextSeq = 1;
        HostView v[x0::kMaxClients];
        HostStash stash;
        int savedN = 0, servedN = 0, emptyN = 0;
    } H;

    void host_save_payload(int view, const std::string& hguid, const std::string& ckey, const std::string& payload)
    {
        if (!tok_ok(ckey, 32) || payload.rfind("V1|", 0) != 0) return;
        std::wstring d = vault_dir();
        bool okLatest = x0::write_text(d + L"latest_" + wide(ckey) + L".txt", payload, true);
        bool okExact = false;
        if (hguid != "latest" && tok_ok(hguid, 40))
            okExact = x0::write_text(d + wide(hguid) + L"_" + wide(ckey) + L".txt", payload, true);
        prune_vault(d);
        ++H.savedN;
        x0::logf("NOLA vault (host): saved view=%d ckey=%s hguid=%s (%zu B, %d records, exact=%d latest=%d)",
                 view, ckey.c_str(), sub8(hguid).c_str(), payload.size(), count_recs(payload), okExact ? 1 : 0, okLatest ? 1 : 0);
    }

    bool host_load_payload(const std::string& hguid, const std::string& ckey, std::string& out, std::string& src)
    {
        out.clear();
        src.clear();
        if (!tok_ok(ckey, 32)) return false;
        std::wstring d = vault_dir();
        if (!hguid.empty() && hguid != "latest" && tok_ok(hguid, 40))
        {
            if (x0::read_text(d + wide(hguid) + L"_" + wide(ckey) + L".txt", out) && out.rfind("V1|", 0) == 0)
            {
                src = "exact";
                return true;
            }
        }
        if (x0::read_text(d + L"latest_" + wide(ckey) + L".txt", out) && out.rfind("V1|", 0) == 0)
        {
            src = "latest";
            return true;
        }
        out.clear();
        return false;
    }

    void host_ask_view(int vi, const std::string& hguid)
    {
        if (vi < 0 || vi >= x0::kMaxClients) return;
        const x0::Peer& p = x0::peer(vi);
        if (p.state != x0::Peer::up || !p.live) return;
        HostView& hv = H.v[vi];
        if (hv.txOn) return;
        hv.askOn = true;
        hv.askSeq = ++H.nextSeq;
        hv.askGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
        hv.askAt = x0::now();
        x0::io_urgent("vault");
    }

    void host_release_lock(const char* why)
    {
        if (H.stash.lockHolder == -1 && H.stash.lockState == 0) return;
        x0::logf("NOLA stash (host): lock released (was holder=%d state=%d reason=%s ver=%llu)",
                 H.stash.lockHolder, H.stash.lockState, why, (unsigned long long)H.stash.ver);
        H.stash.lockHolder = -1;
        H.stash.lockView = -1;
        H.stash.lockState = 0;
        H.stash.lockCommitSeq = 0;
        H.stash.lockAt = 0;
        H.stash.lockHbAt = 0;
        x0::io_urgent("vault");
    }

    std::string host_out_ss()
    {
        if (!x0::is_host() || !stash_on()) return {};
        return std::to_string(H.stash.lockHolder) + "|" + std::to_string(H.stash.ver) + "|" + std::to_string(H.stash.lockState);
    }

    void host_in_sc(int vi, std::string_view val)
    {
        if (!x0::is_host() || !stash_on() || vi < 0 || vi >= x0::kMaxClients || val.empty()) return;
        double now = x0::now();
        int pid = x0::view_pid(vi);
        if (pid <= 0) return;
        HostView& hv = H.v[vi];
        auto f = split(val, '|');
        if (f.empty()) return;
        int mode = std::atoi(f[0].c_str());

        if (mode == 0)
        {
            hv.scMode = 0;
            hv.scSeq = 0;
            hv.scAt = now;
            if (H.stash.lockHolder == pid)
                host_release_lock("client_idle");
            return;
        }

        if (mode == 1 && f.size() >= 3)
        {
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            uint64_t cver = std::strtoull(f[2].c_str(), nullptr, 10);
            hv.scMode = 1;
            hv.scSeq = seq;
            hv.scCver = cver;
            hv.scAt = now;

            if (H.stash.lockHolder == pid)
            {
                H.stash.lockHbAt = now;
                return;
            }
            if (H.stash.lockHolder == -1 && H.stash.lockState == 0)
            {
                if (H.stash.ver > 0 && cver != H.stash.ver)
                {
                    if (now - hv.stDenyLogAt >= 2.0)
                    {
                        hv.stDenyLogAt = now;
                        x0::logf("NOLA stash (host): denied lock claim from pid=%d view=%d (stale cver=%llu != ver=%llu)",
                                 pid, vi, (unsigned long long)cver, (unsigned long long)H.stash.ver);
                    }
                    return;
                }
                H.stash.lockHolder = pid;
                H.stash.lockView = vi;
                H.stash.lockState = 1;
                H.stash.lockCommitSeq = 0;
                H.stash.lockAt = now;
                H.stash.lockHbAt = now;
                x0::logf("NOLA stash (host): lock acquired by pid=%d view=%d seq=%llu ver=%llu",
                         pid, vi, (unsigned long long)seq, (unsigned long long)H.stash.ver);
                x0::io_urgent("vault");
            }
            else if (now - hv.stDenyLogAt >= 2.0)
            {
                hv.stDenyLogAt = now;
                x0::logf("NOLA stash (host): denied lock claim from pid=%d view=%d (busy holder=%d state=%d)",
                         pid, vi, H.stash.lockHolder, H.stash.lockState);
            }
            return;
        }

        if (mode == 2 && f.size() >= 2)
        {
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            hv.scMode = 2;
            hv.scSeq = seq;
            hv.scAt = now;

            if (H.stash.lockHolder == pid)
            {
                H.stash.lockHbAt = now;
                if (seq != 0 && hv.stRxSeq == seq && !hv.stRxOn && hv.stRxDoneVer != 0)
                {
                    x0::logf("NOLA stash (host): SC:2 seq=%llu from pid=%d already committed (doneVer=%llu) -> releasing lock immediately",
                             (unsigned long long)seq, pid, (unsigned long long)hv.stRxDoneVer);
                    host_release_lock("commit_already_done");
                    return;
                }
                if (H.stash.lockState != 2 || H.stash.lockCommitSeq != seq)
                {
                    H.stash.lockState = 2;
                    H.stash.lockCommitSeq = seq;
                    H.stash.lockAt = now;
                    x0::logf("NOLA stash (host): pid=%d view=%d entered committing state seq=%llu",
                             pid, vi, (unsigned long long)seq);
                    x0::io_urgent("vault");
                }
            }
            return;
        }
    }

    void host_in_vb(int vi, std::string_view val)
    {
        if (!x0::is_host() || vi < 0 || vi >= x0::kMaxClients || val.empty()) return;
        double now = x0::now();
        HostView& hv = H.v[vi];
        auto f = split(val, '|');
        if (f.size() < 3) return;
        const std::string& op = f[0];

        // Shared stash ops (#VB TS / TK)
        if (op == "TS" && stash_on() && f.size() >= 4)
        {
            // TS|<seq>|<idx>/<tot>|<chunk...>
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            auto it = split(f[2], '/');
            if (seq == 0 || it.size() != 2) return;
            int idx = std::atoi(it[0].c_str());
            int tot = std::atoi(it[1].c_str());
            if (tot <= 0 || tot > kMaxChunks || idx < 0 || idx >= tot) return;
            std::string chunk = f[3];
            for (size_t k = 4; k < f.size(); ++k) { chunk += '|'; chunk += f[k]; }

            if (!hv.stRxOn && hv.stRxSeq == seq && hv.stRxLastAck >= tot - 1)
            {
                hv.stRxAckUntil = now + 1.5;
                x0::io_urgent("vault");
                return;
            }
            const int pid = x0::view_pid(vi);
            if (H.stash.lockHolder != pid)
            {
                if (now - hv.stDenyLogAt >= 2.0)
                {
                    hv.stDenyLogAt = now;
                    x0::logf("NOLA stash (host): rejected TS seq=%llu from non-holder pid=%d view=%d (lock holder=%d state=%d)",
                             (unsigned long long)seq, pid, vi, H.stash.lockHolder, H.stash.lockState);
                }
                return;
            }
            if (!hv.stRxOn || hv.stRxSeq != seq)
            {
                hv.stRxOn = true;
                hv.stRxSeq = seq;
                hv.stRxDoneVer = 0;
                hv.stRxTot = tot;
                hv.stRxGot = 0;
                hv.stRxChunks.assign((size_t)tot, {});
                hv.stRxHave.assign((size_t)tot, 0);
                hv.stRxAt = now;
            }
            if (idx < hv.stRxTot && !hv.stRxHave[(size_t)idx])
            {
                hv.stRxHave[(size_t)idx] = 1;
                hv.stRxChunks[(size_t)idx] = std::move(chunk);
                ++hv.stRxGot;
            }
            hv.stRxLastAck = idx;
            hv.stRxAckUntil = now + 2.0;
            hv.stRxAt = now;
            if (H.stash.lockHolder == pid) H.stash.lockHbAt = now;
            if (hv.stRxGot >= hv.stRxTot)
            {
                std::string full;
                for (auto& c : hv.stRxChunks) full += c;
                hv.stRxOn = false;
                hv.stRxChunks.clear();
                hv.stRxHave.clear();
                if (full.rfind("S1", 0) == 0)
                {
                    H.stash.payload = std::move(full);
                    ++H.stash.ver;
                    hv.stClientVer = H.stash.ver;
                    hv.stRxDoneVer = H.stash.ver;
                    x0::write_text(vault_dir() + L"shared_stash.txt", H.stash.payload, true);
                    x0::logf("NOLA stash (host): received client edit from pid=%d view=%d seq=%llu -> shared stash ver=%llu (%zu B, %d items)",
                             pid, vi, (unsigned long long)seq, (unsigned long long)H.stash.ver, H.stash.payload.size(), count_recs(H.stash.payload));
                    if (H.stash.lockHolder == pid)
                        host_release_lock("commit_ts_done");
                }
                else
                {
                    x0::logf("NOLA stash (host): ignored malformed TS payload seq=%llu from pid=%d view=%d", (unsigned long long)seq, pid, vi);
                    if (H.stash.lockHolder == pid)
                        host_release_lock("commit_invalid_payload");
                }
            }
            x0::io_urgent("vault");
            return;
        }

        if (op == "TK" && stash_on() && f.size() >= 3)
        {
            // TK|<ver>|<idx>
            uint64_t ver = std::strtoull(f[1].c_str(), nullptr, 10);
            int idx = std::atoi(f[2].c_str());
            if (!hv.stTxOn || hv.stTxVer != ver) return;
            if (idx == hv.stTxIdx)
            {
                ++hv.stTxIdx;
                hv.stTxKickAt = now;
                if (hv.stTxIdx >= (int)hv.stTxChunks.size())
                {
                    hv.stTxOn = false;
                    hv.stTxChunks.clear();
                    hv.stClientVer = ver;
                    x0::logf("NOLA stash (host): pushed shared stash ver=%llu to view=%d", (unsigned long long)ver, vi);
                }
                else x0::io_urgent("vault");
            }
            return;
        }

        if (op == "SP" && stash_on() && f.size() >= 3)
        {
            // SP|<seq>|<ver>
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            uint64_t cver = std::strtoull(f[2].c_str(), nullptr, 10);
            if (seq == 0) return;
            if (H.stash.ver > 0 && !H.stash.payload.empty() && cver != H.stash.ver)
            {
                if (!hv.stTxOn || hv.stTxVer != H.stash.ver)
                {
                    hv.stClientVer = 0;
                    hv.stTxOn = false;
                    hv.stTxChunks.clear();
                    hv.stSeUntil = 0;
                    if (hv.stSpLogSeq != seq || now - hv.stSpLogAt >= 5.0)
                    {
                        hv.stSpLogSeq = seq;
                        hv.stSpLogAt = now;
                        x0::logf("NOLA stash (host): SP seq=%llu cver=%llu from view=%d -> triggering SR ver=%llu",
                                 (unsigned long long)seq, (unsigned long long)cver, vi, (unsigned long long)H.stash.ver);
                    }
                    x0::io_urgent("vault");
                }
            }
            else
            {
                bool fresh = (hv.stSeSeq != seq || now >= hv.stSeUntil);
                hv.stSeSeq = seq;
                hv.stSeVer = H.stash.ver;
                hv.stSeUntil = now + 1.5;
                if (fresh)
                    x0::logf("NOLA stash (host): SP seq=%llu cver=%llu from view=%d -> SE ver=%llu",
                             (unsigned long long)seq, (unsigned long long)cver, vi, (unsigned long long)H.stash.ver);
                x0::io_urgent("vault");
            }
            return;
        }

        if (!enabled()) return;

        if (op == "S" && f.size() >= 6)
        {
            // S|<seq>|<hguid>|<ckey>|<idx>/<tot>|<chunk...>
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            const std::string& hguid = f[2];
            const std::string& ckey = f[3];
            auto it = split(f[4], '/');
            if (seq == 0 || !tok_ok(hguid, 40) || !tok_ok(ckey, 32) || it.size() != 2) return;
            int idx = std::atoi(it[0].c_str());
            int tot = std::atoi(it[1].c_str());
            if (tot <= 0 || tot > kMaxChunks || idx < 0 || idx >= tot) return;
            std::string chunk = f[5];
            for (size_t k = 6; k < f.size(); ++k) { chunk += '|'; chunk += f[k]; }

            if (hv.askOn && hv.askSeq == seq) hv.askOn = false;
            if (!hv.rxOn || hv.rxSeq != seq)
            {
                if (hv.rxSeq == seq && hv.rxLastAck >= tot - 1)
                {
                    hv.rxAckUntil = now + 1.5;
                    x0::io_urgent("vault");
                    return;
                }
                hv.rxOn = true;
                hv.rxSeq = seq;
                hv.rxGuid = hguid;
                hv.rxCkey = ckey;
                hv.rxTot = tot;
                hv.rxGot = 0;
                hv.rxChunks.assign((size_t)tot, {});
                hv.rxHave.assign((size_t)tot, 0);
                hv.rxAt = now;
            }
            if (idx < hv.rxTot && !hv.rxHave[(size_t)idx])
            {
                hv.rxHave[(size_t)idx] = 1;
                hv.rxChunks[(size_t)idx] = std::move(chunk);
                ++hv.rxGot;
            }
            hv.rxLastAck = idx;
            hv.rxAckUntil = now + 2.0;
            hv.rxAt = now;
            if (hv.rxGot >= hv.rxTot)
            {
                std::string full;
                for (auto& c : hv.rxChunks) full += c;
                hv.rxOn = false;
                hv.rxChunks.clear();
                hv.rxHave.clear();
                host_save_payload(vi, hv.rxGuid, hv.rxCkey, full);
            }
            x0::io_urgent("vault");
            return;
        }

        if (op == "G" && f.size() >= 4)
        {
            // G|<seq>|<hguid>|<ckey>
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            const std::string& hguid = f[2];
            const std::string& ckey = f[3];
            if (seq == 0 || !tok_ok(ckey, 32)) return;
            if (hv.txOn && hv.txSeq == seq) return;
            std::string payload, src;
            hv.txOn = true;
            hv.txSeq = seq;
            hv.txGuid = tok_ok(hguid, 40) ? hguid : H.curGuid;
            hv.txAt = now;
            hv.txKickAt = now;
            hv.askOn = false;
            hv.stClientVer = 0;
            hv.stTxOn = false;
            hv.stTxChunks.clear();
            hv.stSeUntil = 0;
            if (host_load_payload(hv.txGuid, ckey, payload, src))
            {
                hv.txEmpty = false;
                hv.txSrc = src;
                hv.txChunks = chunk_str(payload);
                hv.txIdx = 0;
                ++H.servedN;
                x0::logf("NOLA vault (host): serving view=%d ckey=%s hguid=%s src=%s (%zu B, %zu chunks)",
                         vi, ckey.c_str(), sub8(hv.txGuid).c_str(), src.c_str(), payload.size(), hv.txChunks.size());
            }
            else
            {
                hv.txEmpty = true;
                hv.txSrc = "none";
                hv.txChunks.clear();
                hv.txIdx = 0;
                ++H.emptyN;
                x0::logf("NOLA vault (host): no ledger for view=%d ckey=%s hguid=%s -> sending empty (first join)",
                         vi, ckey.c_str(), sub8(hv.txGuid).c_str());
            }
            x0::io_urgent("vault");
            return;
        }

        if (op == "K" && f.size() >= 3)
        {
            // K|<seq>|<idx>
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            int idx = std::atoi(f[2].c_str());
            if (!hv.txOn || hv.txSeq != seq) return;
            if (hv.txEmpty)
            {
                hv.txOn = false;
                return;
            }
            if (idx == hv.txIdx)
            {
                ++hv.txIdx;
                hv.txKickAt = now;
                if (hv.txIdx >= (int)hv.txChunks.size())
                {
                    hv.txOn = false;
                    hv.txChunks.clear();
                    x0::logf("NOLA vault (host): restore transfer seq=%llu complete for view=%d", (unsigned long long)seq, vi);
                }
                else x0::io_urgent("vault");
            }
            return;
        }
    }

    std::string host_out_va(int vi)
    {
        if (!x0::is_host() || vi < 0 || vi >= x0::kMaxClients) return {};
        double now = x0::now();
        HostView& hv = H.v[vi];
        if (enabled())
        {
            if (hv.txOn)
            {
                if (hv.txEmpty)
                    return "E|" + std::to_string(hv.txSeq) + "|" + hv.txGuid;
                if (hv.txIdx < (int)hv.txChunks.size())
                    return "R|" + std::to_string(hv.txSeq) + "|" + hv.txGuid + "|" + hv.txSrc + "|" +
                           std::to_string(hv.txIdx) + "/" + std::to_string((int)hv.txChunks.size()) + "|" + hv.txChunks[(size_t)hv.txIdx];
            }
            if (hv.rxLastAck >= 0 && now < hv.rxAckUntil)
                return "A|" + std::to_string(hv.rxSeq) + "|" + std::to_string(hv.rxLastAck);
            if (hv.askOn)
                return "Q|" + std::to_string(hv.askSeq) + "|" + hv.askGuid;
        }
        if (stash_on())
        {
            if (hv.stRxLastAck >= 0 && now < hv.stRxAckUntil)
                return "TA|" + std::to_string(hv.stRxSeq) + "|" + std::to_string(hv.stRxLastAck) + "|" + std::to_string(hv.stRxDoneVer);
            if (hv.stTxOn && hv.stTxIdx < (int)hv.stTxChunks.size())
                return "SR|" + std::to_string(hv.stTxVer) + "|" +
                       std::to_string(hv.stTxIdx) + "/" + std::to_string((int)hv.stTxChunks.size()) + "|" + hv.stTxChunks[(size_t)hv.stTxIdx];
            if (hv.stSeSeq != 0 && now < hv.stSeUntil)
                return "SE|" + std::to_string(hv.stSeSeq) + "|" + std::to_string(hv.stSeVer);
        }
        return {};
    }

    void host_stash_tick(double now)
    {
        if (!stash_on())
        {
            H.stash.isOpen = false;
            if (H.stash.lockHolder != -1) host_release_lock("sharedstash_off");
            return;
        }
        if (H.stash.lockHolder > 0)
        {
            if (H.stash.lockState == 1 && now - H.stash.lockHbAt > kLockHbTimeout)
                host_release_lock("heartbeat_timeout_5s");
            else if (H.stash.lockState == 2 && now - H.stash.lockAt > kLockCommitTimeout)
                host_release_lock("commit_timeout_25s");
        }
        uintptr_t ctr = 0;
        uint64_t w = 0;
        bool open = s2m_items_open_stash(&ctr, &w);
        if (open)
        {
            if (H.stash.lockHolder > 0)
            {
                bool closed = close_loot_ui();
                H.stash.isOpen = false;
                H.stash.openSnap.clear();
                H.stash.liveSnap.clear();
                ++H.stash.hostBlockedOpens;
                if (now - H.stash.hostBlockToastAt >= 2.0)
                {
                    H.stash.hostBlockToastAt = now;
                    x0::ui_msg("stash", H.stash.lockState == 2 ? "Shared stash is syncing another player's changes..." : "Shared stash is currently in use by another player...", 3.0);
                    x0::logf("NOLA stash (host): blocked local open while pid=%d holds lock (state=%d closed=%d total_blocked=%d)",
                             H.stash.lockHolder, H.stash.lockState, closed ? 1 : 0, H.stash.hostBlockedOpens);
                }
                return;
            }
            if (!H.stash.isOpen)
            {
                H.stash.lockHolder = 0;
                H.stash.lockView = -1;
                H.stash.lockState = 1;
                H.stash.lockCommitSeq = 0;
                H.stash.lockAt = now;
                H.stash.lockHbAt = now;
                x0::logf("NOLA stash (host): lock acquired by host ver=%llu", (unsigned long long)H.stash.ver);
                x0::io_urgent("vault");
                if (H.stash.ver > 0 && H.stash.hostAppliedVer < H.stash.ver && !H.stash.payload.empty())
                {
                    if (stash_apply(ctr, w, H.stash.payload, "host", H.stash.ver))
                        H.stash.hostAppliedVer = H.stash.ver;
                    std::string post;
                    if (stash_capture(ctr, post)) { H.stash.openSnap = post; H.stash.liveSnap = post; }
                    else { H.stash.openSnap = H.stash.payload; H.stash.liveSnap = H.stash.payload; }
                }
                else
                {
                    std::string snap;
                    if (stash_capture(ctr, snap))
                    {
                        H.stash.openSnap = snap;
                        H.stash.liveSnap = snap;
                    }
                }
                H.stash.isOpen = true;
                H.stash.lastPollAt = now;
            }
            else if (now - H.stash.lastPollAt >= 0.25)
            {
                H.stash.lastPollAt = now;
                std::string snap;
                if (stash_capture(ctr, snap)) H.stash.liveSnap = std::move(snap);
            }
        }
        else if (H.stash.isOpen)
        {
            H.stash.isOpen = false;
            if (!H.stash.liveSnap.empty() && (H.stash.liveSnap != H.stash.openSnap || H.stash.ver == 0))
            {
                H.stash.payload = H.stash.liveSnap;
                ++H.stash.ver;
                H.stash.hostAppliedVer = H.stash.ver;
                x0::write_text(vault_dir() + L"shared_stash.txt", H.stash.payload, true);
                x0::logf("NOLA stash (host): updated shared stash ver=%llu (%zu B, %d items)",
                         (unsigned long long)H.stash.ver, H.stash.payload.size(), count_recs(H.stash.payload));
            }
            if (H.stash.lockHolder == 0) host_release_lock("host_closed");
        }
        else if (H.stash.lockHolder == 0)
        {
            host_release_lock("host_not_open");
        }
    }

    void host_tick()
    {
        double now = x0::now();
        host_stash_tick(now);

        int n = x0::hub() ? x0::views() : 1;
        if (n > x0::kMaxClients) n = x0::kMaxClients;
        for (int vi = 0; vi < n; ++vi)
        {
            HostView& hv = H.v[vi];
            const x0::Peer& p = x0::peer(vi);
            if (p.state != x0::Peer::up)
            {
                if (H.stash.lockHolder > 0 && (H.stash.lockView == vi || H.stash.lockHolder == x0::view_pid(vi)))
                    host_release_lock("peer_disconnect");
                hv.txOn = false;
                hv.rxOn = false;
                hv.askOn = false;
                hv.rxLastAck = -1;
                hv.stTxOn = false;
                hv.stRxOn = false;
                hv.stRxDoneVer = 0;
                hv.stRxLastAck = -1;
                hv.stClientVer = 0;
                hv.stSeSeq = 0;
                hv.stSeVer = 0;
                hv.stSeUntil = 0;
                hv.scMode = 0;
                hv.scSeq = 0;
                hv.scCver = 0;
                hv.scAt = 0;
                continue;
            }
            if (enabled())
            {
                if (hv.txOn)
                {
                    if (now - hv.txAt > (hv.txEmpty ? 4.0 : kTxTimeout))
                    {
                        hv.txOn = false;
                        hv.txChunks.clear();
                    }
                    else if (now - hv.txKickAt >= kKickGap)
                    {
                        hv.txKickAt = now;
                        x0::io_urgent("vault");
                    }
                }
                if (hv.rxOn && now - hv.rxAt > kTxTimeout)
                {
                    hv.rxOn = false;
                    hv.rxChunks.clear();
                    hv.rxHave.clear();
                }
                if (hv.askOn && now - hv.askAt > 12.0) hv.askOn = false;
                if (p.live && !hv.txOn && !hv.rxOn && !hv.askOn && now >= hv.periodicAt)
                {
                    hv.periodicAt = now + kPeriodicGap;
                    host_ask_view(vi, "latest");
                }
            }
            if (stash_on())
            {
                if (hv.stRxOn && now - hv.stRxAt > kTxTimeout)
                {
                    hv.stRxOn = false;
                    hv.stRxChunks.clear();
                    hv.stRxHave.clear();
                }
                if (hv.stTxOn)
                {
                    if (now - hv.stTxAt > kTxTimeout)
                    {
                        hv.stTxOn = false;
                        hv.stTxChunks.clear();
                    }
                    else if (now - hv.stTxKickAt >= kKickGap)
                    {
                        hv.stTxKickAt = now;
                        x0::io_urgent("vault");
                    }
                }
                else if (p.live && H.stash.ver > 0 && !H.stash.payload.empty() && hv.stClientVer != H.stash.ver && !hv.txOn && !hv.rxOn && !hv.stRxOn)
                {
                    auto chunks = chunk_str(H.stash.payload);
                    if ((int)chunks.size() <= kMaxChunks)
                    {
                        hv.stTxOn = true;
                        hv.stTxVer = H.stash.ver;
                        hv.stTxChunks = std::move(chunks);
                        hv.stTxIdx = 0;
                        hv.stTxAt = now;
                        hv.stTxKickAt = now;
                        x0::io_urgent("vault");
                    }
                    else
                    {
                        x0::logf("NOLA stash (host): ERROR shared stash ver=%llu too large (%zu chunks > %d); releasing view=%d via SE",
                                 (unsigned long long)H.stash.ver, chunks.size(), kMaxChunks, vi);
                        hv.stClientVer = H.stash.ver;
                        if (hv.stSpLogSeq != 0)
                        {
                            hv.stSeSeq = hv.stSpLogSeq;
                            hv.stSeVer = 0;
                            hv.stSeUntil = now + 1.5;
                            x0::io_urgent("vault");
                        }
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // Client state
    // -------------------------------------------------------------------------
    enum class RState : uint8_t { none = 0, wait_pawn, settle, requesting, receiving };

    struct ClientStash
    {
        uint64_t ver = 0;
        uint64_t appliedVer = 0;
        std::string payload;
        bool isOpen = false;
        std::string openSnap, liveSnap;
        double lastPollAt = 0;

        // Incoming SR
        bool rxOn = false;
        uint64_t rxVer = 0;
        int rxTot = 0, rxGot = 0;
        std::vector<std::string> rxChunks;
        std::vector<uint8_t> rxHave;
        uint64_t rxAckVer = 0;
        int rxAckIdx = -1;
        double rxFinalAckUntil = 0;
        double rxAt = 0;

        // Outgoing TS
        bool txOn = false;
        uint64_t txSeq = 0;
        std::string txPayload;
        std::vector<std::string> txChunks;
        int txIdx = 0;
        double txAt = 0;
        double txKickAt = 0;

        // Shared stash lock state (#SS / #SC)
        int ssHolder = -1;
        uint64_t ssVer = 0;
        int ssState = 0;
        bool ssSeen = false;
        uint64_t claimSeq = 0;
        double tieLogAt = -1e9;

        // Post-reload / connect pull handshake (#VB SP / #VA SE)
        bool synced = false;
        bool pullOn = false;
        uint64_t pullSeq = 0;
        double pullKickAt = 0;
        double blockToastAt = -1e9;
        int blockedOpens = 0;
        bool peerWasUp = false;
    };

    struct ClientState
    {
        std::string ckey;
        uint64_t nextSeq = 100;
        uint64_t lastAskSeq = 0;

        // Upload (#VB S)
        bool txOn = false;
        uint64_t txSeq = 0;
        std::string txGuid;
        std::vector<std::string> txChunks;
        int txIdx = 0;
        double txAt = 0;
        double txKickAt = 0;

        // Restore (#VB G / #VA R / #VB K)
        RState rs = RState::none;
        uint64_t oldPawn = 0;
        std::string rGuid;
        int rHs = -1, rKh = -1;
        uint64_t rSeq = 0;
        std::string rSrc;
        int rTot = 0, rGot = 0;
        std::vector<std::string> rChunks;
        std::vector<uint8_t> rHave;
        int rAckIdx = -1;
        uint64_t rAckSeq = 0;
        double rFinalAckUntil = 0;
        double rAt = 0;
        double rSettleAt = 0;
        double rKickAt = 0;

        ClientStash stash;

        double archiveAt = 0;
        int restoresOk = 0, uploadsOk = 0;
    } C;

    const std::string& client_key()
    {
        if (!C.ckey.empty()) return C.ckey;
        std::wstring p = x0::bridge_dir() + L"vault_cid.txt";
        std::string s;
        if (x0::read_text(p, s))
        {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
            if (tok_ok(s, 32)) { C.ckey = s; return C.ckey; }
        }
        std::random_device rd;
        uint64_t a = ((uint64_t)rd() << 32) ^ (uint64_t)rd() ^ GetTickCount64() ^ ((uint64_t)GetCurrentProcessId() << 17);
        char buf[32];
        std::snprintf(buf, sizeof buf, "%012llx", (unsigned long long)(a & 0xFFFFFFFFFFFFULL));
        C.ckey = buf;
        x0::write_text(p, C.ckey + "\n", true);
        x0::logf("NOLA vault (client): created persistent ckey=%s", C.ckey.c_str());
        return C.ckey;
    }

    bool client_capture(std::string& payload, int& wornN, int& packN, long long& moneyOut)
    {
        payload.clear();
        wornN = 0;
        packN = 0;
        moneyOut = 0;
        x0::Ref pw = local_pawn();
        if (!pw || !s2x_isn::ready()) return false;
        uintptr_t ctr = s2x_isn::pawnCtr(pw.address());
        if (!ctr) return false;

        long long money = 0;
        get_money(pw, money);
        int hp = 100;
        get_hp(pw, hp);
        moneyOut = money;

        std::string out = "V1|" + std::to_string(money) + "|" + std::to_string(hp);

        std::unordered_set<uint32_t> wornUids;
        uint32_t eqIds[17] = {};
        if (s2x_isn::eq_uids(static_cast<uintptr_t>(pw.address()), eqIds))
        {
            for (int s = 1; s <= 16; ++s)
            {
                uint32_t uid = eqIds[s];
                if (uid == 0 || uid >= 0xfffffff0u) continue;
                s2x_is::IState st;
                if (!s2x_isn::capture(uid, st) || st.sid.empty()) continue;
                if (is_protected_item(uid, st.sid)) continue;
                wornUids.insert(uid);
                out += ";W|" + std::to_string(s) + "|" + s2x_is::encSid(st);
                ++wornN;
            }
        }

        std::vector<s2x_is::Inst> insts;
        if (!s2x_isn::list(ctr, false, true, insts)) return false;
        for (const auto& it : insts)
        {
            if (it.n <= 0 || it.st.sid.empty()) continue;
            if (wornUids.count(it.uid) > 0) continue;
            if (is_protected_item(it.uid, it.st.sid)) continue;
            out += ";I|" + std::to_string(it.n) + "|" + s2x_is::encSid(it.st);
            ++packN;
        }

        payload = std::move(out);
        return true;
    }

    void client_start_upload(uint64_t seq, const std::string& hguid, const char* why)
    {
        if (!x0::is_client() || !enabled()) return;
        if (C.rs != RState::none) return;
        std::string payload;
        int wn = 0, pn = 0;
        long long money = 0;
        if (!client_capture(payload, wn, pn, money))
        {
            x0::logf("NOLA vault (client): capture skipped (%s): pawn/inventory not ready", why);
            return;
        }
        auto chunks = chunk_str(payload);
        if ((int)chunks.size() > kMaxChunks)
        {
            x0::logf("NOLA vault (client): capture too large (%zu B, %zu chunks) — skipped", payload.size(), chunks.size());
            return;
        }
        C.txOn = true;
        C.txSeq = seq ? seq : ++C.nextSeq;
        C.txGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
        C.txChunks = std::move(chunks);
        C.txIdx = 0;
        C.txAt = x0::now();
        C.txKickAt = C.txAt;
        x0::logf("NOLA vault (client): uploading snapshot (%s, hguid=%s, seq=%llu, worn=%d pack=%d money=%lld, %zu B / %zu chunks)",
                 why, sub8(C.txGuid).c_str(), (unsigned long long)C.txSeq, wn, pn, money, payload.size(), C.txChunks.size());
        x0::io_urgent("vault");
    }

    void client_start_stash_upload(const std::string& payload)
    {
        if (!x0::is_client() || !stash_on() || x0::peer().state != x0::Peer::up) return;
        auto chunks = chunk_str(payload);
        if ((int)chunks.size() > kMaxChunks)
        {
            x0::logf("NOLA stash (client): stash snapshot too large (%zu B) — skipped", payload.size());
            return;
        }
        C.stash.txOn = true;
        C.stash.txSeq = ++C.nextSeq;
        C.stash.txPayload = payload;
        C.stash.txChunks = std::move(chunks);
        C.stash.txIdx = 0;
        C.stash.txAt = x0::now();
        C.stash.txKickAt = C.stash.txAt;
        x0::logf("NOLA stash (client): uploading edited shared stash seq=%llu (%zu B, %d items / %zu chunks)",
                 (unsigned long long)C.stash.txSeq, payload.size(), count_recs(payload), C.stash.txChunks.size());
        x0::io_urgent("vault");
    }

    struct WornRec
    {
        int slot = 0;
        s2x_is::IState st;
    };
    struct PackRec
    {
        long long n = 0;
        s2x_is::IState st;
    };

    bool client_apply_payload(const std::string& payload)
    {
        x0::Ref pw = local_pawn();
        if (!pw || !s2x_isn::ready()) return false;
        uintptr_t ctr = s2x_isn::pawnCtr(pw.address());
        if (!ctr) return false;

        auto recs = split(payload, ';');
        if (recs.empty()) return false;
        auto hdr = split(recs[0], '|');
        if (hdr.size() < 2 || hdr[0] != "V1") return false;
        long long wantMoney = std::strtoll(hdr[1].c_str(), nullptr, 10);

        std::vector<WornRec> worn;
        std::vector<PackRec> pack;
        for (size_t i = 1; i < recs.size(); ++i)
        {
            if (recs[i].empty()) continue;
            auto f = split(recs[i], '|');
            if (f.size() < 3) continue;
            s2x_is::IState st;
            if (!s2x_is::decSid(f[2], st) || st.sid.empty()) continue;
            if (f[0] == "W")
            {
                int slot = std::atoi(f[1].c_str());
                if (slot >= 1 && slot <= 16) worn.push_back({slot, std::move(st)});
            }
            else if (f[0] == "I")
            {
                long long n = std::strtoll(f[1].c_str(), nullptr, 10);
                if (n > 0) pack.push_back({n, std::move(st)});
            }
        }

        int unequipped = 0, keptProtected = 0;
        uint32_t eqIds[17] = {};
        if (s2x_isn::eq_uids(static_cast<uintptr_t>(pw.address()), eqIds))
        {
            for (int s = 1; s <= 16; ++s)
            {
                uint32_t uid = eqIds[s];
                if (uid == 0 || uid >= 0xfffffff0u) continue;
                s2x_is::IState curSt;
                std::string sid;
                if (s2x_isn::capture(uid, curSt)) sid = curSt.sid;
                if (is_protected_item(uid, sid)) { ++keptProtected; continue; }
                std::string err;
                if (s2n_join_api_unequip(pw.address(), s, &err)) ++unequipped;
            }
        }

        std::vector<s2x_is::Inst> cur;
        int wiped = 0, wipeFail = 0;
        if (s2x_isn::list(ctr, false, false, cur))
        {
            for (const auto& it : cur)
            {
                if (it.n <= 0) continue;
                if (is_protected_item(it.uid, it.st.sid)) { ++keptProtected; continue; }
                long long done = 0;
                if (s2x_isn::remove(ctr, it.uid, it.n, done) && done > 0) ++wiped;
                else ++wipeFail;
            }
        }

        int created = 0, createFail = 0, eqOk = 0, eqFail = 0;
        for (const auto& w : worn)
        {
            uint32_t uid = 0;
            if (!s2x_isn::create(ctr, w.st, 1, uid) || uid == 0)
            {
                ++createFail;
                x0::logf("NOLA vault (client): create worn %s slot=%d failed", w.st.sid.c_str(), w.slot);
                continue;
            }
            ++created;
            std::string err;
            bool ok = s2n_join_api_equip_uid(pw.address(), uid, w.slot, &err);
            if (!ok) ok = s2n_join_api_equip(pw.address(), &w.st.sid, w.slot, &err);
            if (ok) ++eqOk;
            else
            {
                ++eqFail;
                x0::logf("NOLA vault (client): equip %s slot=%d uid=%u failed: %s", w.st.sid.c_str(), w.slot, uid, err.c_str());
            }
        }

        for (const auto& p : pack)
        {
            uint32_t uid = 0;
            if (s2x_isn::create(ctr, p.st, p.n, uid)) ++created;
            else
            {
                ++createFail;
                x0::logf("NOLA vault (client): create pack %s x%lld failed", p.st.sid.c_str(), p.n);
            }
        }

        long long curMoney = 0;
        if (get_money(pw, curMoney) && curMoney != wantMoney)
            mod_money(pw, wantMoney - curMoney);

        ++C.restoresOk;
        x0::logf("NOLA vault (client): RESTORED from host (%s, hguid=%s): unreq=%d wiped=%d (fail=%d) kept_q=%d created=%d (fail=%d) worn=%d/%zu money=%lld->%lld",
                 C.rSrc.c_str(), sub8(C.rGuid).c_str(), unequipped, wiped, wipeFail, keptProtected, created, createFail, eqOk, worn.size(), curMoney, wantMoney);
        return true;
    }

    void client_finish_restore(bool scheduleArchive)
    {
        C.rs = RState::none;
        C.rChunks.clear();
        C.rHave.clear();
        x0::screen_text_clear("vault");
        if (scheduleArchive) C.archiveAt = x0::now() + 3.0;
    }

    void client_in_ss(std::string_view val)
    {
        if (!x0::is_client() || !stash_on() || val.empty()) return;
        auto f = split(val, '|');
        if (f.size() < 3) return;
        int holder = std::atoi(f[0].c_str());
        uint64_t ver = std::strtoull(f[1].c_str(), nullptr, 10);
        int state = std::atoi(f[2].c_str());
        C.stash.ssHolder = holder;
        C.stash.ssVer = ver;
        C.stash.ssState = state;
        C.stash.ssSeen = true;
        if (ver != 0 && ver != C.stash.ver && !C.stash.rxOn && !C.stash.txOn && !C.stash.pullOn && C.rs == RState::none)
        {
            C.stash.pullOn = true;
            C.stash.pullSeq = ++C.nextSeq;
            C.stash.pullKickAt = 0;
        }
    }

    std::string client_out_sc()
    {
        if (!x0::is_client() || !stash_on()) return {};
        if (C.stash.txOn && C.stash.txSeq != 0)
            return "2|" + std::to_string(C.stash.txSeq);
        if (C.stash.isOpen && C.stash.claimSeq != 0)
            return "1|" + std::to_string(C.stash.claimSeq) + "|" + std::to_string(C.stash.ver);
        return "0";
    }

    void client_in_va(std::string_view val)
    {
        if (!x0::is_client() || val.empty()) return;
        double now = x0::now();
        auto f = split(val, '|');
        if (f.size() < 3) return;
        const std::string& op = f[0];

        // Shared stash ops (#VA SR / TA / SE)
        if (op == "SE" && stash_on())
        {
            // SE|<seq>|<ver>
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            uint64_t ver = std::strtoull(f[2].c_str(), nullptr, 10);
            if (seq != 0 && seq == C.stash.pullSeq)
            {
                if (!C.stash.synced || C.stash.pullOn)
                    x0::logf("NOLA stash (client): SE confirmed seq=%llu ver=%llu (local ver=%llu) -> synced=1",
                             (unsigned long long)seq, (unsigned long long)ver, (unsigned long long)C.stash.ver);
                if (ver == 0)
                {
                    C.stash.ver = 0;
                    C.stash.appliedVer = 0;
                    C.stash.payload.clear();
                }
                C.stash.synced = true;
                C.stash.pullOn = false;
            }
            return;
        }

        if (op == "TA" && stash_on())
        {
            // TA|<seq>|<idx>[|<doneVer>]
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            int idx = std::atoi(f[2].c_str());
            uint64_t doneVer = f.size() >= 4 ? std::strtoull(f[3].c_str(), nullptr, 10) : 0;
            if (!C.stash.txOn || C.stash.txSeq != seq) return;
            if (idx == C.stash.txIdx)
            {
                ++C.stash.txIdx;
                C.stash.txKickAt = now;
                if (C.stash.txIdx >= (int)C.stash.txChunks.size())
                {
                    const size_t nChunks = C.stash.txChunks.size();
                    C.stash.txOn = false;
                    C.stash.txChunks.clear();
                    if (!C.stash.txPayload.empty())
                    {
                        C.stash.payload = std::move(C.stash.txPayload);
                        C.stash.txPayload.clear();
                    }
                    if (doneVer > 0)
                    {
                        C.stash.ver = doneVer;
                        C.stash.appliedVer = doneVer;
                        C.stash.synced = true;
                    }
                    x0::logf("NOLA stash (client): upload seq=%llu (%zu chunks) confirmed by host -> ver=%llu",
                             (unsigned long long)seq, nChunks, (unsigned long long)C.stash.ver);
                    x0::io_urgent("vault");
                }
                else x0::io_urgent("vault");
            }
            return;
        }

        if (op == "SR" && stash_on() && f.size() >= 4)
        {
            // SR|<ver>|<idx>/<tot>|<chunk...>
            uint64_t ver = std::strtoull(f[1].c_str(), nullptr, 10);
            auto it = split(f[2], '/');
            if (ver == 0 || it.size() != 2) return;
            int idx = std::atoi(it[0].c_str());
            int tot = std::atoi(it[1].c_str());
            if (tot <= 0 || tot > kMaxChunks || idx < 0 || idx >= tot) return;
            std::string chunk = f[3];
            for (size_t k = 4; k < f.size(); ++k) { chunk += '|'; chunk += f[k]; }

            if (ver == C.stash.ver && !C.stash.rxOn)
            {
                C.stash.synced = true;
                C.stash.pullOn = false;
                C.stash.rxAckVer = ver;
                C.stash.rxAckIdx = idx;
                C.stash.rxFinalAckUntil = now + 1.5;
                x0::io_urgent("vault");
                return;
            }
            if (!C.stash.rxOn || C.stash.rxVer != ver)
            {
                C.stash.rxOn = true;
                C.stash.rxVer = ver;
                C.stash.rxTot = tot;
                C.stash.rxGot = 0;
                C.stash.rxChunks.assign((size_t)tot, {});
                C.stash.rxHave.assign((size_t)tot, 0);
                C.stash.rxAt = now;
            }
            if (idx < C.stash.rxTot && !C.stash.rxHave[(size_t)idx])
            {
                C.stash.rxHave[(size_t)idx] = 1;
                C.stash.rxChunks[(size_t)idx] = std::move(chunk);
                ++C.stash.rxGot;
            }
            C.stash.rxAckVer = ver;
            C.stash.rxAckIdx = idx;
            C.stash.rxAt = now;
            if (C.stash.rxGot >= C.stash.rxTot)
            {
                std::string full;
                for (auto& c : C.stash.rxChunks) full += c;
                C.stash.rxOn = false;
                C.stash.rxChunks.clear();
                C.stash.rxHave.clear();
                C.stash.rxFinalAckUntil = now + 1.5;
                if (full.rfind("S1", 0) == 0)
                {
                    C.stash.ver = ver;
                    C.stash.payload = std::move(full);
                    C.stash.synced = true;
                    C.stash.pullOn = false;
                    x0::logf("NOLA stash (client): cached shared stash ver=%llu (%zu B, %d items) -> synced=1",
                             (unsigned long long)ver, C.stash.payload.size(), count_recs(C.stash.payload));
                }
            }
            x0::io_urgent("vault");
            return;
        }

        if (!enabled()) return;

        if (op == "Q")
        {
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            const std::string& hguid = f[2];
            if (seq == 0 || seq == C.lastAskSeq) return;
            if (C.rs != RState::none) return;
            C.lastAskSeq = seq;
            client_start_upload(seq, hguid, hguid == "latest" ? "periodic" : "host_save");
            return;
        }

        if (op == "A")
        {
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            int idx = std::atoi(f[2].c_str());
            if (!C.txOn || C.txSeq != seq) return;
            if (idx == C.txIdx)
            {
                ++C.txIdx;
                C.txKickAt = now;
                if (C.txIdx >= (int)C.txChunks.size())
                {
                    C.txOn = false;
                    ++C.uploadsOk;
                    x0::logf("NOLA vault (client): upload seq=%llu (hguid=%s, %zu chunks) confirmed by host",
                             (unsigned long long)seq, sub8(C.txGuid).c_str(), C.txChunks.size());
                    C.txChunks.clear();
                }
                else x0::io_urgent("vault");
            }
            return;
        }

        if (op == "E")
        {
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            if (C.rs != RState::requesting || C.rSeq != seq) return;
            C.rAckSeq = seq;
            C.rAckIdx = 0;
            C.rFinalAckUntil = now + 1.5;
            std::string hg = C.rGuid;
            x0::logf("NOLA vault (client): host has no ledger yet for hguid=%s (first join) -> keeping host save gear & seeding vault", sub8(hg).c_str());
            client_finish_restore(true);
            client_start_upload(0, hg, "first_join_seed");
            x0::io_urgent("vault");
            return;
        }

        if (op == "R" && f.size() >= 6)
        {
            uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
            const std::string& src = f[3];
            auto it = split(f[4], '/');
            if ((C.rs != RState::requesting && C.rs != RState::receiving) || C.rSeq != seq || it.size() != 2) return;
            int idx = std::atoi(it[0].c_str());
            int tot = std::atoi(it[1].c_str());
            if (tot <= 0 || tot > kMaxChunks || idx < 0 || idx >= tot) return;
            std::string chunk = f[5];
            for (size_t k = 6; k < f.size(); ++k) { chunk += '|'; chunk += f[k]; }

            if (C.rs == RState::requesting)
            {
                C.rs = RState::receiving;
                C.rSrc = src;
                C.rTot = tot;
                C.rGot = 0;
                C.rChunks.assign((size_t)tot, {});
                C.rHave.assign((size_t)tot, 0);
            }
            if (idx < C.rTot && !C.rHave[(size_t)idx])
            {
                C.rHave[(size_t)idx] = 1;
                C.rChunks[(size_t)idx] = std::move(chunk);
                ++C.rGot;
            }
            C.rAckSeq = seq;
            C.rAckIdx = idx;
            C.rKickAt = now;
            if (C.rGot >= C.rTot)
            {
                std::string full;
                for (auto& c : C.rChunks) full += c;
                C.rFinalAckUntil = now + 1.5;
                bool ok = client_apply_payload(full);
                if (!ok) x0::logf("NOLA vault (client): failed to apply restored ledger (%zu B)", full.size());
                client_finish_restore(true);
            }
            x0::io_urgent("vault");
            return;
        }
    }

    std::string client_out_vb()
    {
        if (!x0::is_client()) return {};
        double now = x0::now();
        if (enabled())
        {
            if (C.rs == RState::requesting)
                return "G|" + std::to_string(C.rSeq) + "|" + C.rGuid + "|" + client_key();
            if (C.rs == RState::receiving || (C.rAckIdx >= 0 && now < C.rFinalAckUntil))
                return "K|" + std::to_string(C.rAckSeq) + "|" + std::to_string(C.rAckIdx);
            if (C.txOn && C.txIdx < (int)C.txChunks.size())
                return "S|" + std::to_string(C.txSeq) + "|" + C.txGuid + "|" + client_key() + "|" +
                       std::to_string(C.txIdx) + "/" + std::to_string((int)C.txChunks.size()) + "|" + C.txChunks[(size_t)C.txIdx];
        }
        if (stash_on())
        {
            if (C.stash.rxOn || (C.stash.rxAckIdx >= 0 && now < C.stash.rxFinalAckUntil))
                return "TK|" + std::to_string(C.stash.rxAckVer) + "|" + std::to_string(C.stash.rxAckIdx);
            if (C.stash.txOn && C.stash.txIdx < (int)C.stash.txChunks.size())
                return "TS|" + std::to_string(C.stash.txSeq) + "|" +
                       std::to_string(C.stash.txIdx) + "/" + std::to_string((int)C.stash.txChunks.size()) + "|" + C.stash.txChunks[(size_t)C.stash.txIdx];
            if (C.rs == RState::none && C.stash.pullOn && !C.stash.rxOn && !C.stash.txOn && C.stash.pullSeq != 0)
                return "SP|" + std::to_string(C.stash.pullSeq) + "|" + std::to_string(C.stash.ver);
        }
        return {};
    }

    void client_stash_tick(double now)
    {
        if (!stash_on()) { C.stash.isOpen = false; return; }
        bool peerUp = x0::peer().state == x0::Peer::up;
        if (!peerUp)
        {
            if (C.stash.peerWasUp)
            {
                C.stash.peerWasUp = false;
                C.stash.synced = false;
                C.stash.ver = 0;
                C.stash.appliedVer = 0;
                C.stash.payload.clear();
                C.stash.txPayload.clear();
                C.stash.rxOn = false;
                C.stash.rxChunks.clear();
                C.stash.rxHave.clear();
                C.stash.ssHolder = -1;
                C.stash.ssVer = 0;
                C.stash.ssState = 0;
                C.stash.ssSeen = false;
                C.stash.claimSeq = 0;
            }
        }
        else if (!C.stash.peerWasUp)
        {
            C.stash.peerWasUp = true;
            if (!C.stash.synced && !C.stash.pullOn && !C.stash.rxOn && !C.stash.txOn)
            {
                C.stash.pullOn = true;
                C.stash.pullSeq = ++C.nextSeq;
                C.stash.pullKickAt = 0;
                x0::logf("NOLA stash (client): peer up -> armed SP pull seq=%llu ver=%llu",
                         (unsigned long long)C.stash.pullSeq, (unsigned long long)C.stash.ver);
            }
        }
        if (C.stash.rxOn && now - C.stash.rxAt > kTxTimeout)
        {
            C.stash.rxOn = false;
            C.stash.rxChunks.clear();
            C.stash.rxHave.clear();
        }
        if (C.stash.txOn)
        {
            const int txMyPid = x0::my_pid();
            const bool txLockLost = (C.stash.ssHolder != -1 && C.stash.ssHolder != txMyPid);
            const bool txVerStale = (C.stash.ssVer != 0 && C.stash.ssVer != C.stash.ver);
            if (now - C.stash.txAt > kTxTimeout || !peerUp || txLockLost || txVerStale)
            {
                const char* why = !peerUp ? "peer_down" : (txLockLost ? "lock_lost" : (txVerStale ? "ver_stale" : "timeout_25s"));
                x0::logf("NOLA stash (client): commit upload seq=%llu aborted (%s) -> restoring cached payload on next open",
                         (unsigned long long)C.stash.txSeq, why);
                C.stash.txOn = false;
                C.stash.txChunks.clear();
                C.stash.txPayload.clear();
                C.stash.appliedVer = 0;
                x0::io_urgent("vault");
            }
            else if (now - C.stash.txKickAt >= kKickGap)
            {
                C.stash.txKickAt = now;
                x0::io_urgent("vault");
            }
        }
        if (C.rs != RState::none) return;

        if (peerUp && C.stash.pullOn && !C.stash.rxOn && !C.stash.txOn)
        {
            if (C.stash.pullSeq == 0) C.stash.pullSeq = ++C.nextSeq;
            if (C.stash.pullKickAt == 0 || now - C.stash.pullKickAt >= 1.0)
            {
                if (C.stash.pullKickAt == 0)
                    x0::logf("NOLA stash (client): sending SP seq=%llu ver=%llu",
                             (unsigned long long)C.stash.pullSeq, (unsigned long long)C.stash.ver);
                C.stash.pullKickAt = now;
                x0::io_urgent("vault");
            }
        }

        uintptr_t ctr = 0;
        uint64_t w = 0;
        bool open = s2m_items_open_stash(&ctr, &w);
        const int myPid = x0::my_pid();
        if (open)
        {
            const bool lockBusy = (C.stash.ssHolder != -1 && C.stash.ssHolder != myPid);
            const bool verStale = (C.stash.ssVer != 0 && C.stash.ver != C.stash.ssVer);
            if (C.stash.isOpen)
            {
                if (lockBusy || verStale)
                {
                    bool closed = close_loot_ui();
                    C.stash.isOpen = false;
                    C.stash.claimSeq = 0;
                    C.stash.appliedVer = 0;
                    C.stash.openSnap.clear();
                    C.stash.liveSnap.clear();
                    ++C.stash.blockedOpens;
                    x0::ui_msg("stash", (verStale && !lockBusy) ? "Syncing shared stash..." : "Shared stash was opened by another player at the same time.", 3.0);
                    if (now - C.stash.tieLogAt >= 2.0)
                    {
                        C.stash.tieLogAt = now;
                        x0::logf("NOLA stash (client): %s while open (host holder=%d state=%d ssVer=%llu ver=%llu myPid=%d closed=%d) -> discarded without upload",
                                 lockBusy ? "tiebreak lost" : "version updated", C.stash.ssHolder, C.stash.ssState,
                                 (unsigned long long)C.stash.ssVer, (unsigned long long)C.stash.ver, myPid, closed ? 1 : 0);
                    }
                    x0::io_urgent("vault");
                    return;
                }
                if (now - C.stash.lastPollAt >= 0.25)
                {
                    C.stash.lastPollAt = now;
                    std::string snap;
                    if (stash_capture(ctr, snap)) C.stash.liveSnap = std::move(snap);
                }
                return;
            }
            const bool needSync = (!C.stash.synced && (peerUp || C.stash.pullOn)) || C.stash.rxOn || C.stash.txOn || verStale;
            if (lockBusy || needSync)
            {
                bool closed = close_loot_ui();
                C.stash.isOpen = false;
                C.stash.claimSeq = 0;
                C.stash.openSnap.clear();
                C.stash.liveSnap.clear();
                ++C.stash.blockedOpens;
                if (needSync && !C.stash.pullOn && !C.stash.rxOn && !C.stash.txOn && peerUp)
                {
                    C.stash.pullOn = true;
                    C.stash.pullSeq = ++C.nextSeq;
                    C.stash.pullKickAt = 0;
                }
                if (now - C.stash.blockToastAt >= 2.0)
                {
                    C.stash.blockToastAt = now;
                    const char* msg = lockBusy
                        ? (C.stash.ssState == 2 ? "Shared stash is syncing another player's changes..." : "Shared stash is currently in use by another player...")
                        : (C.stash.txOn ? "Shared stash is saving your changes..." : "Syncing shared stash...");
                    x0::ui_msg("stash", msg, 3.0);
                    x0::logf("NOLA stash (client): blocked open (busy=%d holder=%d state=%d synced=%d rx=%d tx=%d ver=%llu ssVer=%llu pull=%d closed=%d total_blocked=%d)",
                             lockBusy ? 1 : 0, C.stash.ssHolder, C.stash.ssState, C.stash.synced ? 1 : 0,
                             C.stash.rxOn ? 1 : 0, C.stash.txOn ? 1 : 0,
                             (unsigned long long)C.stash.ver, (unsigned long long)C.stash.ssVer,
                             C.stash.pullOn ? 1 : 0, closed ? 1 : 0, C.stash.blockedOpens);
                }
                return;
            }
            if (C.stash.ver > 0 && C.stash.appliedVer != C.stash.ver && !C.stash.payload.empty())
            {
                if (stash_apply(ctr, w, C.stash.payload, "client", C.stash.ver))
                    C.stash.appliedVer = C.stash.ver;
                std::string post;
                if (stash_capture(ctr, post)) { C.stash.openSnap = post; C.stash.liveSnap = post; }
                else { C.stash.openSnap = C.stash.payload; C.stash.liveSnap = C.stash.payload; }
            }
            else
            {
                std::string snap;
                if (stash_capture(ctr, snap))
                {
                    C.stash.openSnap = snap;
                    C.stash.liveSnap = snap;
                }
            }
            C.stash.isOpen = true;
            C.stash.claimSeq = ++C.nextSeq;
            C.stash.lastPollAt = now;
            x0::logf("NOLA stash (client): opened stash & claiming lock seq=%llu ver=%llu myPid=%d",
                     (unsigned long long)C.stash.claimSeq, (unsigned long long)C.stash.ver, myPid);
            x0::io_urgent("vault");
        }
        else if (C.stash.isOpen)
        {
            C.stash.isOpen = false;
            C.stash.claimSeq = 0;
            const bool lostLock = (C.stash.ssHolder != -1 && C.stash.ssHolder != myPid);
            const bool safeToUpload = !lostLock && C.stash.synced && !C.stash.rxOn && !C.stash.txOn && (C.stash.ver == 0 || C.stash.appliedVer == C.stash.ver);
            if (lostLock)
            {
                C.stash.appliedVer = 0;
                x0::logf("NOLA stash (client): tiebreak lost on close (holder=%d myPid=%d) -> discarded without upload", C.stash.ssHolder, myPid);
                x0::io_urgent("vault");
            }
            else if (!safeToUpload)
            {
                x0::logf("NOLA stash (client): skipped upload on close (synced=%d ver=%llu applied=%llu)",
                         C.stash.synced ? 1 : 0, (unsigned long long)C.stash.ver, (unsigned long long)C.stash.appliedVer);
                x0::io_urgent("vault");
            }
            else if (!C.stash.liveSnap.empty() && C.stash.liveSnap != C.stash.openSnap)
            {
                client_start_stash_upload(C.stash.liveSnap);
            }
            else
            {
                x0::io_urgent("vault");
            }
        }
    }

    void client_tick()
    {
        double now = x0::now();
        client_stash_tick(now);
        if (!enabled()) return;

        if (C.txOn)
        {
            if (now - C.txAt > kTxTimeout || x0::peer().state != x0::Peer::up)
            {
                x0::logf("NOLA vault (client): upload seq=%llu aborted (timeout or peer left)", (unsigned long long)C.txSeq);
                C.txOn = false;
                C.txChunks.clear();
            }
            else if (now - C.txKickAt >= kKickGap)
            {
                C.txKickAt = now;
                x0::io_urgent("vault");
            }
        }

        if (C.rs == RState::wait_pawn)
        {
            if (now - C.rAt > 90.0)
            {
                x0::log("NOLA vault (client): restore timed out waiting for new pawn");
                client_finish_restore(false);
                return;
            }
            x0::Ref pw = local_pawn();
            if (pw && pw.address() != C.oldPawn && s2x_isn::ready() && s2x_isn::pawnCtr(pw.address()) != 0)
            {
                C.rs = RState::settle;
                C.rSettleAt = now + 0.6;
                x0::ui_msg("vault", "Restoring your gear from host vault...", 15.0);
            }
            return;
        }

        if (C.rs == RState::settle)
        {
            if (now < C.rSettleAt) return;
            if (x0::peer().state != x0::Peer::up)
            {
                if (now - C.rAt > 30.0)
                {
                    x0::log("NOLA vault (client): host not up after 30 s — restore cancelled");
                    client_finish_restore(false);
                }
                return;
            }
            C.rs = RState::requesting;
            C.rSeq = ++C.nextSeq;
            C.rAt = now;
            C.rKickAt = now;
            x0::logf("NOLA vault (client): requesting ledger seq=%llu hguid=%s ckey=%s",
                     (unsigned long long)C.rSeq, sub8(C.rGuid).c_str(), client_key().c_str());
            x0::io_urgent("vault");
            return;
        }

        if (C.rs == RState::requesting || C.rs == RState::receiving)
        {
            if (now - C.rAt > kTxTimeout)
            {
                x0::logf("NOLA vault (client): restore seq=%llu timed out (got %d/%d chunks)", (unsigned long long)C.rSeq, C.rGot, C.rTot);
                client_finish_restore(false);
                return;
            }
            if (now - C.rKickAt >= kKickGap)
            {
                C.rKickAt = now;
                x0::io_urgent("vault");
            }
            return;
        }

        if (C.archiveAt > 0 && now >= C.archiveAt)
        {
            C.archiveAt = 0;
            s2m_save::vaultArchiveSave();
            x0::log("NOLA vault (client): scheduled singleplayer archive save in SaveGamesNOLA\\");
        }
    }

    void init()
    {
        x0::own_tag(x0::Mod::save, "VA", [] { return host_out_va(0); });
        x0::own_tag_hub(x0::Mod::save, "VA", [](int v) { return host_out_va(v); });
        x0::own_tag(x0::Mod::save, "VB", [] { return client_out_vb(); });
        x0::own_tag(x0::Mod::save, "SS", [] { return host_out_ss(); });
        x0::own_tag(x0::Mod::save, "SC", [] { return client_out_sc(); });
        x0::on_tag_view(x0::Mod::save, "VB", [](std::string_view val, const x0::Snap&, int v) { host_in_vb(v, val); });
        x0::on_tag(x0::Mod::save, "VA", [](std::string_view val, const x0::Snap&) { client_in_va(val); });
        x0::on_tag_view(x0::Mod::save, "SC", [](std::string_view val, const x0::Snap&, int v) { host_in_sc(v, val); });
        x0::on_tag(x0::Mod::save, "SS", [](std::string_view val, const x0::Snap&) { client_in_ss(val); });
        x0::every(x0::Mod::save, "vaultTick", x0::Rate::t100, [] {
            if (!enabled() && !stash_on()) return;
            if (x0::is_host()) host_tick();
            else if (x0::is_client()) client_tick();
        });
        x0::on_role(x0::Mod::save, [](const std::string&, const std::string&) {
            const uint64_t hSeq = H.nextSeq;
            const uint64_t cSeq = C.nextSeq;
            std::string ckey = std::move(C.ckey);
            H = HostState{};
            H.nextSeq = hSeq;
            C = ClientState{};
            C.nextSeq = cSeq;
            C.ckey = std::move(ckey);
            x0::screen_text_clear("vault");
            x0::screen_text_clear("stash");
        });
        x0::status(x0::Mod::save, [] {
            std::string st;
            if (!stash_on()) st = " sharedstash=0";
            else if (x0::is_host()) st = " sharedstash=1 ver=" + std::to_string(H.stash.ver) +
                                         " lock=" + std::to_string(H.stash.lockHolder) + ":" + std::to_string(H.stash.lockState) +
                                         " blocked=" + std::to_string(H.stash.hostBlockedOpens);
            else st = " sharedstash=1 ver=" + std::to_string(C.stash.ver) +
                      " synced=" + std::to_string(C.stash.synced ? 1 : 0) +
                      " ss=" + std::to_string(C.stash.ssHolder) + ":" + std::to_string(C.stash.ssState) +
                      " pull=" + std::to_string(C.stash.pullOn ? 1 : 0) +
                      " blocked=" + std::to_string(C.stash.blockedOpens);
            if (!enabled()) return "vault: off" + st;
            if (x0::is_host())
                return "vault: host guid=" + sub8(H.curGuid) + " saved=" + std::to_string(H.savedN) + " served=" + std::to_string(H.servedN) + " empty=" + std::to_string(H.emptyN) + st;
            return "vault: client ckey=" + (C.ckey.empty() ? "-" : C.ckey) + " rs=" + std::to_string((int)C.rs) + " restored=" + std::to_string(C.restoresOk) + " uploaded=" + std::to_string(C.uploadsOk) + st;
        });
    }

    ::x0::ModReg g_reg(::x0::Mod::save, "vault", &init);
}

void host_on_load(const std::string& hguid)
{
    if (!x0::is_host()) return;
    if (enabled())
    {
        H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
        x0::logf("NOLA vault (host): active save guid=%s (loaded)", sub8(H.curGuid).c_str());
    }
    if (stash_on())
    {
        H.stash.isOpen = false;
        host_release_lock("host_on_load");
        std::string saved;
        if (tok_ok(hguid, 40) && x0::read_text(vault_dir() + wide(hguid) + L"_stash.txt", saved) && saved.rfind("S1", 0) == 0)
        {
            H.stash.payload = std::move(saved);
            ++H.stash.ver;
            H.stash.hostAppliedVer = 0;
            x0::logf("NOLA stash (host): loaded saved shared stash for hguid=%s -> ver=%llu (%d items)",
                     sub8(hguid).c_str(), (unsigned long long)H.stash.ver, count_recs(H.stash.payload));
        }
        else
        {
            H.stash.ver = 0;
            H.stash.hostAppliedVer = 0;
            H.stash.payload.clear();
        }
        for (int i = 0; i < x0::kMaxClients; ++i)
        {
            H.v[i].stClientVer = 0;
            H.v[i].stTxOn = false;
            H.v[i].stTxChunks.clear();
            H.v[i].stRxOn = false;
            H.v[i].stRxDoneVer = 0;
            H.v[i].stRxChunks.clear();
            H.v[i].stRxHave.clear();
            H.v[i].stSeUntil = 0;
            H.v[i].scMode = 0;
            H.v[i].scSeq = 0;
            H.v[i].scCver = 0;
            H.v[i].scAt = 0;
        }
    }
}

void host_on_save(const std::string& hguid)
{
    if (!x0::is_host()) return;
    if (stash_on() && H.stash.ver > 0 && !H.stash.payload.empty() && tok_ok(hguid, 40))
    {
        x0::write_text(vault_dir() + wide(hguid) + L"_stash.txt", H.stash.payload, true);
        x0::logf("NOLA stash (host): archived shared stash ver=%llu for hguid=%s (%d items)",
                 (unsigned long long)H.stash.ver, sub8(hguid).c_str(), count_recs(H.stash.payload));
    }
    if (!enabled()) return;
    H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    int n = x0::hub() ? x0::views() : 1;
    if (n > x0::kMaxClients) n = x0::kMaxClients;
    int asked = 0;
    for (int vi = 0; vi < n; ++vi)
    {
        if (x0::peer(vi).state == x0::Peer::up && x0::peer(vi).live)
        {
            host_ask_view(vi, H.curGuid);
            ++asked;
        }
    }
    x0::logf("NOLA vault (host): host saved guid=%s -> requested client snapshot from %d live client(s)", sub8(H.curGuid).c_str(), asked);
}

void client_on_host_save_loaded(const std::string& hguid, int hs, int kh)
{
    if (!x0::is_client()) return;
    C.stash.ver = 0;
    C.stash.appliedVer = 0;
    C.stash.payload.clear();
    C.stash.isOpen = false;
    C.stash.openSnap.clear();
    C.stash.liveSnap.clear();
    C.stash.rxOn = false;
    C.stash.rxChunks.clear();
    C.stash.rxHave.clear();
    C.stash.rxAckIdx = -1;
    C.stash.rxFinalAckUntil = 0;
    C.stash.txOn = false;
    C.stash.txChunks.clear();
    C.stash.txPayload.clear();
    C.stash.claimSeq = 0;
    C.stash.ssHolder = -1;
    C.stash.ssVer = 0;
    C.stash.ssState = 0;
    C.stash.synced = false;
    C.stash.pullOn = true;
    C.stash.pullSeq = ++C.nextSeq;
    C.stash.pullKickAt = 0;
    if (stash_on())
        x0::logf("NOLA stash (client): armed SP pull seq=%llu after host save load (hs=%d kh=%d)",
                 (unsigned long long)C.stash.pullSeq, hs, kh);
    if (!enabled()) return;
    x0::Ref pw = local_pawn();
    C.oldPawn = pw ? pw.address() : 0;
    C.rGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    C.rHs = hs;
    C.rKh = kh;
    C.rs = RState::wait_pawn;
    C.rAt = x0::now();
    C.archiveAt = 0;
    C.txOn = false;
    C.txChunks.clear();
    x0::logf("NOLA vault (client): armed restore for host save guid=%s (hs=%d kh=%d, oldPawn=0x%llx)",
             sub8(C.rGuid).c_str(), hs, kh, (unsigned long long)C.oldPawn);
}

void client_push_now(const std::string& why)
{
    if (!x0::is_client() || !enabled()) return;
    if (x0::peer().state != x0::Peer::up) return;
    client_start_upload(0, "latest", why.c_str());
}

bool client_upload_busy()
{
    return x0::is_client() && ((enabled() && C.txOn) || (stash_on() && C.stash.txOn));
}

bool client_restore_pending()
{
    return x0::is_client() && enabled() && C.rs != RState::none;
}
}
