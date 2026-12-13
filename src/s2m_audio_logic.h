// Pure decision logic for mirrored mutant vocal events (roars, screams, howls, growls, barks): the
// event table the host's Wwise hook filters on, the per-actor rate gate, the wire form, the
// receiver's sequence rule and its duplicate check against the copy's own sound. No engine types,
// so the offline wshot test builds it directly.
#pragma once
#include "s2m_wvoice_logic.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace s2m_audio_logic
{
// Wwise short id of an event: FNV-1 over the lower-cased event name.
constexpr uint32_t ak_fnv1(const char *s)
{
    uint32_t h = 0x811c9dc5u;
    for (; *s; ++s)
    {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c >= 'A' && c <= 'Z')
            c = static_cast<unsigned char>(c + 32);
        h = (h * 0x01000193u) ^ c;
    }
    return h;
}

enum MvClass : uint8_t
{
    kMvRoar = 0,
    kMvScream,
    kMvHowl,
    kMvGrowl,
    kMvBark,
    kMvClassCount
};
constexpr const char *kMvClassName[kMvClassCount] = {"roar", "scream", "howl", "growl", "bark"};

struct MvEvRow
{
    uint32_t id;
    const char *name;
    const char *mutant; // folder token under Events/Mutants
    uint8_t cls;
};
#define S2M_MV_EV(name, mutant, cls) {::s2m_audio_logic::ak_fnv1(name), name, mutant, cls}
// One-shot vocal events of the mutant species. Loops (breathing, idle chatter, necrophagia) and the
// attack whooshes that the copy's own montage plays are deliberately absent.
inline constexpr MvEvRow kMvEvs[] = {
    S2M_MV_EV("SFX_Bloodsucker_Alert_Roar", "Bloodsucker", kMvRoar),
    S2M_MV_EV("SFX_Bloodsucker_Scream_Combat", "Bloodsucker", kMvScream),
    S2M_MV_EV("SFX_Bloodsucker_Scream_voice", "Bloodsucker", kMvScream),
    S2M_MV_EV("SFX_AshyBloodsucker_Alert_Roar", "AshyBloodsucker", kMvRoar),
    S2M_MV_EV("SFX_AshyBloodsucker_Scream", "AshyBloodsucker", kMvScream),
    S2M_MV_EV("SFX_BlindDog_Alert_Roar", "BlindDog", kMvRoar),
    S2M_MV_EV("SFX_BlindDog_Alert_Bark", "BlindDog", kMvBark),
    S2M_MV_EV("SFX_BlindDog_Bark", "BlindDog", kMvBark),
    S2M_MV_EV("SFX_BlindDog_Bark_Combat", "BlindDog", kMvBark),
    S2M_MV_EV("SFX_BlindDog_Growl_Combat", "BlindDog", kMvGrowl),
    S2M_MV_EV("SFX_BlindDog_Howl_Combat", "BlindDog", kMvHowl),
    S2M_MV_EV("SFX_Boar_Roar", "Boar", kMvRoar),
    S2M_MV_EV("SFX_Cat_Roar", "Cat", kMvRoar),
    S2M_MV_EV("SFX_Chimera_Roar", "Chimera", kMvRoar),
    S2M_MV_EV("SFX_Controller_Attack_Roar", "Controller", kMvRoar),
    S2M_MV_EV("SFX_Controller_Roar", "Controller", kMvRoar),
    S2M_MV_EV("SFX_Controller_Howl", "Controller", kMvHowl),
    S2M_MV_EV("SFX_Deer_Roar", "Deer", kMvRoar),
    S2M_MV_EV("SFX_Flesh_Alert_Roar", "Flesh", kMvRoar),
    S2M_MV_EV("SFX_Flesh_Roar", "Flesh", kMvRoar),
    S2M_MV_EV("SFX_Jerboa_Roar", "Jerboa", kMvRoar),
    S2M_MV_EV("SFX_PseudoDog_Alert_Roar", "PseudoDog", kMvRoar),
    S2M_MV_EV("SFX_PseudoDog_Howl", "PseudoDog", kMvHowl),
    S2M_MV_EV("SFX_Pseudogiant_Roar", "Pseudogiant", kMvRoar),
    S2M_MV_EV("SFX_Snork_Growl", "Snork", kMvGrowl),
    S2M_MV_EV("SFX_Snork_Threat_Alert_Short_Roar", "Snork", kMvRoar),
};
#undef S2M_MV_EV
constexpr size_t kMvEvCount = sizeof kMvEvs / sizeof kMvEvs[0];

// Row index of a Wwise short id, or -1 when the event is not a relayed vocal.
inline int mv_find(uint32_t id)
{
    for (size_t i = 0; i < kMvEvCount; ++i)
        if (kMvEvs[i].id == id)
            return static_cast<int>(i);
    return -1;
}

// Host: the same actor repeating the same vocal inside this window is dropped. Wwise posts a vocal
// once per line, but a looping montage or a retrigger would otherwise flood the wire.
constexpr double kMvGapS = 0.8;
// Host: how long a relayed entry stays on the wire. A lost snapshot is covered by the next one.
constexpr double kMvKeepS = 0.6;
// Host: entries kept on the wire at once.
constexpr size_t kMvWireMax = 8;
// Receiver: a vocal posted by the copy's own animation this recently counts as already heard.
constexpr uint64_t kMvNativeWinMs = 1500;
// Receiver: copies further than this from the listener stay silent.
constexpr double kMvMaxDistCm = 12000.0;

class MvGate
{
  public:
    explicit MvGate(size_t cap = 256) : last_(cap)
    {
    }
    // True when this (actor, event) pair may be relayed at `now`.
    bool allow(uint32_t nm, uint16_t ev, double now, double gap = kMvGapS)
    {
        const uint64_t k = (static_cast<uint64_t>(nm) << 16) | ev;
        if (const double *t = last_.find(k))
            if (now >= *t && now - *t < gap)
                return false;
        last_.put(k, now);
        return true;
    }
    void clear()
    {
        last_.clear();
    }

  private:
    wvoice::LruMap<uint64_t, double> last_;
};

struct MvWire
{
    uint16_t ev = 0;
    uint32_t nm = 0;
    uint32_t seq = 0;
};

inline void mv_encode(std::string &out, const MvWire &w)
{
    if (!out.empty())
        out.push_back(';');
    out += std::to_string(w.ev);
    out.push_back(',');
    out += std::to_string(w.nm);
    out.push_back(',');
    out += std::to_string(w.seq);
}

namespace detail
{
inline bool num(std::string_view s, uint64_t &v, uint64_t max)
{
    if (s.empty() || s.size() > 10)
        return false;
    v = 0;
    for (char c : s)
    {
        if (c < '0' || c > '9')
            return false;
        v = v * 10u + static_cast<uint64_t>(c - '0');
    }
    return v <= max;
}
} // namespace detail

// Parses one `ev,nm,seq` token. Rejects anything malformed, an event past the table, a zero actor or
// a zero sequence.
inline bool mv_decode(std::string_view tok, MvWire &w)
{
    const size_t c1 = tok.find(',');
    if (c1 == std::string_view::npos)
        return false;
    const size_t c2 = tok.find(',', c1 + 1);
    if (c2 == std::string_view::npos)
        return false;
    uint64_t ev = 0, nm = 0, seq = 0;
    if (!detail::num(tok.substr(0, c1), ev, kMvEvCount - 1) ||
        !detail::num(tok.substr(c1 + 1, c2 - c1 - 1), nm, 0xffffffffull) ||
        !detail::num(tok.substr(c2 + 1), seq, 0xffffffffull) || nm == 0 || seq == 0)
        return false;
    w.ev = static_cast<uint16_t>(ev);
    w.nm = static_cast<uint32_t>(nm);
    w.seq = static_cast<uint32_t>(seq);
    return true;
}

// Receiver sequence rule: a token plays once. A sequence that goes backwards after a quiet spell
// means the sender restarted, so it is accepted from there.
inline bool mv_seq_accept(uint32_t &last, double &rxAt, uint32_t seq, double now)
{
    if (seq == 0)
        return false;
    if (seq < last && now - rxAt > 2.0)
        last = seq - 1;
    if (seq <= last)
        return false;
    last = seq;
    rxAt = now;
    return true;
}

// True when the copy's own animation already posted this vocal (`nativeMs` = tick of its last post, 0 = never).
inline bool mv_native_heard(uint64_t nativeMs, uint64_t nowMs)
{
    return nativeMs != 0 && nowMs >= nativeMs && nowMs - nativeMs < kMvNativeWinMs;
}

// Trailing numeric id of an actor name ("BP_AI_Bloodsucker_C_2147457419" -> 2147457419), 0 when absent.
inline uint32_t mv_actor_nm(std::string_view name)
{
    const size_t u = name.rfind('_');
    if (u == std::string_view::npos)
        return 0;
    uint64_t v = 0;
    if (!detail::num(name.substr(u + 1), v, 0xffffffffull))
        return 0;
    return static_cast<uint32_t>(v);
}

// Asset folders to try, in order, for a vocal row: the layouts the shipped mutant events use.
inline std::vector<std::string> mv_folders(std::string_view mutant)
{
    const std::string m(mutant);
    return {m + "/" + m + "_Voice", m + "/" + m + "_SFX/Voice", m + "/" + m + "_SFX", m};
}
} // namespace s2m_audio_logic
