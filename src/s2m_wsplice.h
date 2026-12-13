#pragma once
#include "s2m_savefile.h"

#include <cstdint>
#include <expected>
#include <functional>
#include <string>

namespace s2m_wsplice
{
using Opt = s2m_savefile::Opt;

struct Codec
{
    std::function<bool(const std::string &stream, uint32_t rawSize, std::string &raw, std::string &err)> dec;
    std::function<bool(const std::string &raw, std::string &stream, std::string &err)> enc;
};

struct Out
{
    std::string file;
    s2m_savefile::Report rep;
    size_t worldRaw = 0, clientRaw = 0, outRaw = 0;
    size_t items = 0;
    uint32_t money = 0;
    std::string strip;
    size_t stripIn = 0, stripOut = 0;
    // P2 inventory instrumentation: the splice replaces the host character's
    // inventory container with the client's. Keep both sides visible.
    size_t hostItems = 0, clientItems = 0;
    uint32_t hostMoney = 0, clientMoney = 0;
    size_t remapMiss = 0, remapUntracked = 0;
    std::string hostInv, clientInv;
    // Quickslot write into a host-player world: empty when none was requested, else none (already equal), patched
    // or fail (the world is kept as it was).
    std::string quickAct, quickWhy;
};

enum class ErrCode : uint8_t
{
    BadFrame,
    BadSize,
    CodecFailed,
    DecodedSizeMismatch,
    BadVersion,
    EncoderEmpty,
    ReadBackMismatch,
};
struct Err
{
    ErrCode code = ErrCode::BadFrame;
    std::string detail;
};

// Canonical typed API. `decode`/`encode` below are the bool/string wrappers kept for existing callers.
auto decode_expected(const std::string &file, const Codec &c) -> std::expected<std::string, Err>;
auto encode_expected(const std::string &raw, const Codec &c) -> std::expected<std::string, Err>;
auto decode(const std::string &file, const Codec &c, std::string &raw, std::string &err) -> bool;
auto encode(const std::string &raw, const Codec &c, std::string &file, std::string &err) -> bool;
auto run_raw(const std::string &clientRaw, const std::string &worldFile, const Codec &c, const s2m_savefile::Opt &o,
             bool fresh, Out &out, std::string &raw, std::string &err) -> bool;
auto run(const std::string &clientFile, const std::string &worldFile, const Codec &c, const s2m_savefile::Opt &o,
         Out &out, std::string &err) -> bool;
} // namespace s2m_wsplice
