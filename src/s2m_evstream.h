#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace s2m_evstream
{
struct Entry
{
    uint64_t seq = 0;
    std::string ev;
};

struct Host
{
    uint64_t epoch = 1;
    uint64_t saveKh = 0;
    std::vector<Entry> log;
    uint64_t ackV[4] = {};
    // Set when a view joins: the joiner's first ack seeds ackV[v] (assigned, not max-merged) and nothing is emitted
    // to that view until it arrives, so a joiner is never replayed from the log top.
    bool seedPending[4] = {};

    void reset(uint64_t newEpoch, uint64_t kh = 0)
    {
        epoch = newEpoch ? newEpoch : 1;
        saveKh = kh;
        log.clear();
        for (auto &a : ackV)
            a = 0;
    }

    void set_save_kh(uint64_t kh)
    {
        saveKh = kh;
    }

    void on_join(int v)
    {
        if (v >= 0 && v < 4)
            seedPending[v] = true;
    }

    void sync_from_log(const std::vector<std::string> &items, uint64_t newEpoch)
    {
        const uint64_t ep = newEpoch ? newEpoch : 1;
        if (ep != epoch || items.size() < log.size())
        {
            // A new epoch restarts each view at the loaded save: no ack may stay above saveKh, set by the caller.
            const bool epChanged = ep != epoch;
            const uint64_t cap = epChanged ? std::min<uint64_t>(saveKh, items.size()) : items.size();
            epoch = ep;
            log.clear();
            for (auto &a : ackV)
                a = std::min<uint64_t>(a, cap);
        }
        for (size_t i = log.size(); i < items.size(); ++i)
            log.push_back({static_cast<uint64_t>(i + 1), items[i]});
    }

    uint64_t append(const std::string &ev)
    {
        uint64_t s = static_cast<uint64_t>(log.size() + 1);
        log.push_back({s, ev});
        return s;
    }

    // Rolls the log back to newLen. An epoch change also moves the loaded-save base to newSaveKh; no ack may stay above
    // that base or above the shorter log.
    void truncate(size_t newLen, uint64_t newEpoch, uint64_t newSaveKh)
    {
        log.clear();
        const bool epChanged = newEpoch != 0 && newEpoch != epoch;
        if (epChanged)
            saveKh = newSaveKh;
        if (newEpoch)
            epoch = newEpoch;
        const uint64_t cap = epChanged ? std::min<uint64_t>(saveKh, newLen) : static_cast<uint64_t>(newLen);
        for (auto &a : ackV)
            a = std::min<uint64_t>(a, cap);
    }

    struct Snap
    {
        uint64_t epoch = 0;
        uint64_t saveKh = 0;
        size_t logSize = 0;
        uint64_t ackV[4] = {};
        uint8_t seedMask = 0;

        bool operator==(const Snap &o) const
        {
            return epoch == o.epoch && saveKh == o.saveKh && logSize == o.logSize && seedMask == o.seedMask &&
                   ackV[0] == o.ackV[0] && ackV[1] == o.ackV[1] && ackV[2] == o.ackV[2] && ackV[3] == o.ackV[3];
        }
    };

    Snap snapshot() const
    {
        Snap s;
        s.epoch = epoch;
        s.saveKh = saveKh;
        s.logSize = log.size();
        for (int i = 0; i < 4; ++i)
        {
            s.ackV[i] = ackV[i];
            if (seedPending[i])
                s.seedMask |= static_cast<uint8_t>(1u << i);
        }
        return s;
    }

    static bool parse_ack(std::string_view raw, uint64_t &epOut, uint64_t &ackOut)
    {
        if (raw.empty())
            return false;
        size_t c = raw.find(',');
        if (c == std::string_view::npos || c == 0 || c + 1 >= raw.size())
            return false;
        return parse_u64(raw.substr(0, c), epOut) && parse_u64(raw.substr(c + 1), ackOut);
    }

    void on_ack(int v, std::string_view raw)
    {
        if (v < 0 || v >= 4)
            return;
        uint64_t ep = 0, ack = 0;
        if (!parse_ack(raw, ep, ack))
            return;
        if (ack > log.size())
            ack = log.size();
        if (seedPending[v])
        {
            // A joiner that has not heard an epoch reports 0; its loaded-save cursor is authoritative. A joiner
            // holding a foreign epoch cannot be placed in this log, so it restarts from the top (string dedupe holds).
            ackV[v] = (ep == 0 || ep == epoch) ? ack : 0;
            seedPending[v] = false;
            return;
        }
        if (ep == 0)
        {
            // A freshly seeded client on the same host epoch reports epoch 0 with its loaded-save cursor; accept it
            // directly so a reload to a lower or equal save kh never stalls behind the pre-reload ackV[v].
            ackV[v] = ack;
            return;
        }
        if (ep != epoch)
            return;
        if (ack > ackV[v])
            ackV[v] = ack;
    }

    std::string emit(int v, size_t maxBatch = 12, size_t maxBytes = 900) const
    {
        if (v < 0 || v >= 4 || log.empty() || seedPending[v])
            return {};
        uint64_t from = ackV[v];
        if (from >= log.size())
            return {};
        std::string out = "#EV:" + std::to_string(epoch) + "," + std::to_string(saveKh) + ";";
        size_t sent = 0;
        for (size_t i = static_cast<size_t>(from); i < log.size() && sent < maxBatch; ++i)
        {
            std::string piece = std::to_string(log[i].seq) + ":" + log[i].ev;
            if (sent > 0 && out.size() + 1 + piece.size() > maxBytes)
                break;
            if (sent > 0)
                out.push_back('|');
            out += piece;
            ++sent;
        }
        return sent > 0 ? out : std::string();
    }

    static bool parse_u64(std::string_view s, uint64_t &out)
    {
        if (s.empty())
            return false;
        uint64_t v = 0;
        for (char ch : s)
        {
            if (ch < '0' || ch > '9')
                return false;
            uint64_t d = static_cast<uint64_t>(ch - '0');
            if (v > (UINT64_MAX - d) / 10)
                return false;
            v = v * 10 + d;
        }
        out = v;
        return true;
    }
};

struct Client
{
    uint64_t epoch = 0;
    uint64_t saveKh = 0;
    uint64_t nextSeq = 1;
    std::map<uint64_t, std::string> buf;
    size_t maxBuf = 256;
    int64_t seededKh = -1;  // loaded-save kh the cursor was last seeded from; -1 = not seeded yet
    uint64_t seededGen = 0; // loaded-save stamp generation last seeded from (re-seeds on same-kh reloads)

    void reset(uint64_t startAfter = 0)
    {
        epoch = 0;
        saveKh = startAfter;
        nextSeq = startAfter + 1;
        buf.clear();
    }

    // Seeds the cursor from the loaded save's kh and records it, so a seeded cursor is told apart from a fresh one.
    void seed(uint64_t kh, uint64_t gen = 0)
    {
        reset(kh);
        seededKh = static_cast<int64_t>(kh);
        seededGen = gen;
    }

    bool ingest(std::string_view raw, uint64_t &outSaveKh)
    {
        if (raw.rfind("#EV:", 0) == 0)
            raw.remove_prefix(4);
        size_t sc = raw.find(';');
        if (sc == std::string_view::npos || sc == 0)
            return false;
        std::string_view head = raw.substr(0, sc);
        size_t cm = head.find(',');
        if (cm == std::string_view::npos)
            return false;
        uint64_t ep = 0, skh = 0;
        if (!Host::parse_u64(head.substr(0, cm), ep) || !Host::parse_u64(head.substr(cm + 1), skh))
            return false;
        if (ep == 0)
            return false;
        if (epoch != ep)
        {
            // A real epoch change (host rollback) moves the cursor back to the new save kh when it is ahead of it. A
            // cursor at or below that kh keeps its place: a trailing cursor replays events the save already holds, and
            // the save's string counts dedupe them. The first epoch after a seed keeps the seeded cursor.
            if (epoch != 0)
                nextSeq = std::min(nextSeq, skh + 1);
            epoch = ep;
            buf.clear();
        }
        saveKh = skh;
        outSaveKh = skh;
        std::string_view body = raw.substr(sc + 1);
        size_t pos = 0;
        bool added = false;
        while (pos < body.size())
        {
            size_t bar = body.find('|', pos);
            std::string_view ent = body.substr(pos, bar == std::string_view::npos ? std::string_view::npos : bar - pos);
            pos = bar == std::string_view::npos ? body.size() : bar + 1;
            size_t col = ent.find(':');
            if (col == std::string_view::npos || col == 0 || col + 1 >= ent.size())
                continue;
            uint64_t seq = 0;
            if (!Host::parse_u64(ent.substr(0, col), seq))
                continue;
            if (seq < nextSeq)
                continue;
            if (buf.size() >= maxBuf && !buf.count(seq))
                continue;
            buf[seq] = std::string(ent.substr(col + 1));
            added = true;
        }
        return added;
    }

    // Delivers strictly in-order. Stops at first gap or failed delivery.
    // Passes live = (seq > saveKh) so live gap recovery never drops V effects.
    int drain(const std::function<bool(uint64_t seq, const std::string &ev, bool live)> &deliver, int maxPerTick = 16)
    {
        int done = 0;
        while (done < maxPerTick)
        {
            auto it = buf.find(nextSeq);
            if (it == buf.end())
                break;
            bool live = nextSeq > saveKh;
            if (!deliver(nextSeq, it->second, live))
                break;
            buf.erase(it);
            ++nextSeq;
            ++done;
        }
        return done;
    }

    struct Snap
    {
        uint64_t epoch = 0;
        uint64_t saveKh = 0;
        uint64_t nextSeq = 1;
        size_t bufSize = 0;
        int64_t seededKh = -1;

        bool operator==(const Snap &o) const
        {
            return epoch == o.epoch && saveKh == o.saveKh && nextSeq == o.nextSeq && bufSize == o.bufSize &&
                   seededKh == o.seededKh;
        }
    };

    Snap snapshot() const
    {
        return Snap{epoch, saveKh, nextSeq, buf.size(), seededKh};
    }

    std::string ack() const
    {
        uint64_t acked = nextSeq > 0 ? nextSeq - 1 : 0;
        return "#EA:" + std::to_string(epoch) + "," + std::to_string(acked);
    }
};

inline std::string format_host_event(const char *act, int view, const Host::Snap &before, const Host::Snap &after,
                                     bool rebuilt)
{
    std::string s = "quest.ev_host act=";
    s += act;
    s += " view=" + std::to_string(view);
    s += " epoch_old=" + std::to_string(before.epoch);
    s += " epoch_new=" + std::to_string(after.epoch);
    s += " save_kh_old=" + std::to_string(before.saveKh);
    s += " save_kh_new=" + std::to_string(after.saveKh);
    s += " log_old=" + std::to_string(before.logSize);
    s += " log_new=" + std::to_string(after.logSize);
    s += " rebuilt=" + std::to_string(rebuilt ? 1 : 0);
    s += " ack0=" + std::to_string(after.ackV[0]);
    s += " ack1=" + std::to_string(after.ackV[1]);
    s += " ack2=" + std::to_string(after.ackV[2]);
    s += " ack3=" + std::to_string(after.ackV[3]);
    s += " seed_pending=" + std::to_string(static_cast<unsigned>(after.seedMask));
    return s;
}

inline std::string format_cli_seed(const char *act, uint64_t kh, int64_t prevSeededKh, int loadedKh, bool hasPawn,
                                   bool lsholdBusy, bool rbReady, bool vaultBusy, uint64_t evBase, uint64_t epoch)
{
    std::string s = "quest.ev_seed act=";
    s += act;
    s += " kh=" + std::to_string(kh);
    s += " prev=" + std::to_string(prevSeededKh);
    s += " loaded_kh=" + std::to_string(loadedKh);
    s += " pawn=" + std::to_string(hasPawn ? 1 : 0);
    s += " lshold_busy=" + std::to_string(lsholdBusy ? 1 : 0);
    s += " rb_ready=" + std::to_string(rbReady ? 1 : 0);
    s += " vault_busy=" + std::to_string(vaultBusy ? 1 : 0);
    s += " base=" + std::to_string(evBase);
    s += " epoch=" + std::to_string(epoch);
    return s;
}

inline std::string format_cli_epoch(const Client::Snap &before, const Client::Snap &after, uint64_t skh,
                                    uint64_t evBase)
{
    std::string s = "quest.ev_epoch first=";
    s += (before.epoch == 0 ? "1" : "0");
    s += " from=" + std::to_string(before.epoch);
    s += " to=" + std::to_string(after.epoch);
    s += " skh=" + std::to_string(skh);
    s += " next_before=" + std::to_string(before.nextSeq);
    s += " next_after=" + std::to_string(after.nextSeq);
    s += " base=" + std::to_string(evBase);
    s += " seeded_kh=" + std::to_string(after.seededKh);
    s += " buf=" + std::to_string(after.bufSize);
    return s;
}

inline std::string format_cli_ack(const Client::Snap &snap, bool first)
{
    const uint64_t acked = snap.nextSeq > 0 ? snap.nextSeq - 1 : 0;
    return "quest.ev_ack epoch=" + std::to_string(snap.epoch) + " acked=" + std::to_string(acked) +
           " first=" + (first ? "1" : "0");
}

inline std::string format_cli_apply(uint64_t epoch, uint64_t applied, uint64_t skipped, uint64_t covered,
                                    uint64_t failed, uint64_t firstSeq, uint64_t lastSeq, uint64_t windowSec)
{
    std::string s = "quest.ev_apply epoch=" + std::to_string(epoch);
    s += " applied=" + std::to_string(applied);
    s += " skipped=" + std::to_string(skipped);
    s += " covered=" + std::to_string(covered);
    s += " failed=" + std::to_string(failed);
    s += " first_seq=" + std::to_string(firstSeq);
    s += " last_seq=" + std::to_string(lastSeq);
    s += " window_s=" + std::to_string(windowSec);
    return s;
}
} // namespace s2m_evstream
