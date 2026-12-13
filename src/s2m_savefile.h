#pragma once
#include <array>
#include <cstdint>
#include <expected>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace s2m_savefile
{
constexpr size_t kMinSavBytes = 12;
constexpr size_t kMinRawBytes = 16;
constexpr size_t kOffNameTable = 5;
constexpr uint32_t kVersion = 0xBB;
constexpr uint32_t kVersionU21 = 0xBE;
constexpr uint32_t kVersion6b8Arr = 0xBC;
inline bool g_acceptU21 = true;
inline bool known_version(uint32_t v)
{
    return v == kVersion || (g_acceptU21 && v == kVersionU21);
}
constexpr uint32_t kNone = 0xffffffffu;
constexpr uint32_t kItem = 0x30000000u;
constexpr uint32_t kCont = 0x38000000u;
constexpr uint32_t kIdx = 0x07ffffffu;

enum class ParseErrCode : uint8_t
{
    TooShort,
    BadVersion,
    BadNameTable,
    MissingSection,
    ReadPastEnd,
    CorruptSection,
};

struct Unk : std::runtime_error
{
    ParseErrCode code = ParseErrCode::CorruptSection;
    using std::runtime_error::runtime_error;
    Unk(ParseErrCode c, const std::string &what) : std::runtime_error(what), code(c)
    {
    }
};

struct ParseErr
{
    ParseErrCode code = ParseErrCode::CorruptSection;
    std::string detail;
};

enum class Tk : uint8_t
{
    ref = 0,
    sid = 1,
    fname = 2
};

struct Tape
{
    size_t p = 0;
    Tk k = Tk::ref;
};

struct Names
{
    uint32_t nto = 0;
    std::vector<std::vector<std::vector<std::string>>> groups;
    std::vector<std::vector<std::unordered_map<std::string, uint16_t>>> index;
    std::vector<std::string> added;
    auto parse(const std::string &b) -> void;
    auto blob() const -> std::string;
    auto name(int g, uint8_t t, uint16_t i) const -> const std::string &;
    auto get(int g, uint8_t t, const std::string &n) -> uint16_t;
};

struct Item
{
    uint32_t idx = 0;
    size_t at = 0, end = 0;
    uint32_t owner = kNone;
    uint8_t sidT = 0;
    uint16_t sidI = 0;
    uint32_t count = 0;
    uint16_t gx = 1, gy = 1;
    uint8_t b40 = 0, b41 = 0, b60 = 0;
    int dtype = -1;
    std::vector<Tape> tape;
};

struct GridPos
{
    uint32_t id = 0;
    uint16_t x = 0, y = 0;
};

struct Cont
{
    uint32_t idx = 0;
    size_t at = 0, end = 0, atD0 = 0, at110 = 0, endGrid = 0;
    uint32_t money = 0;
    uint8_t sidT = 0;
    uint16_t sidI = 0;
    std::vector<uint32_t> arr110;
    std::vector<GridPos> grid;
    uint16_t gw = 0, gh = 0;
    std::vector<Tape> tape;
};

struct Unit
{
    size_t at = 0, end = 0, atPos = 0, atU148 = 0;
    size_t s668 = 0, e668 = 0, s678 = 0, e678 = 0, s6a8 = 0, e6a8 = 0;
    size_t atHand = 0, atInv = 0, atSlots = 0;
    uint8_t sidT = 0;
    uint16_t sidI = 0;
    uint32_t u148[8] = {};
    uint32_t hand[4] = {};
    uint32_t inv = kNone;
    uint8_t slotK[17] = {};
    uint32_t slotV[17] = {};
    std::vector<Tape> tape;
};

struct Parsed
{
    Names names;
    std::vector<Item> items;
    std::unordered_map<uint32_t, size_t> itemAt;
    uint32_t icnt = 0;
    size_t isec = 0, iend = 0;
    std::vector<Cont> conts;
    uint32_t ccnt = 0;
    size_t csec = 0, cend = 0;
    Unit unit;
    uint32_t nextUnitSidT = 0, nextUnitSidI = 0;
};

struct ItemView
{
    std::string sid;
    uint32_t count = 0;
    uint16_t gx = 0, gy = 0;
    uint8_t b40 = 0, b60 = 0;
    uint32_t weight = 0;
    int dtype = -1;
    size_t bytes = 0;
    bool inArr = false;
    std::vector<std::string> attach, upgA, upgB, set48, set98;
    uint32_t u98 = 0;
    uint32_t cond = 0;
    bool hasState = false;
    uint32_t rounds = 0, mag = 0;
    std::string ammo, cart;
    auto key() const -> std::string;
};

struct Char
{
    float pos[3] = {};
    uint32_t u148[8] = {};
    uint32_t inv = kNone;
    uint32_t money = 0;
    uint32_t hand = kNone;
    std::vector<std::pair<uint8_t, uint32_t>> slots;
    std::vector<std::string> slotSids;
    std::string quick[4];
    uint16_t gw = 0, gh = 0;
    size_t nArr = 0;
    std::vector<uint32_t> ids;
    std::vector<ItemView> items;
};

struct Opt
{
    bool keepPos = true;
    bool vitals = true;
    bool strip = true;
    bool keepHostQuestItems = false;
    bool keepHostComp668 = false;
    std::set<std::string> questSids;
    bool hasOverridePos = false;
    float overridePos[3] = {0, 0, 0};
    // Quickslots to write into a host-player world (wsplice fresh mode). Spliced saves keep the donor's own.
    bool hasQuick = false;
    std::array<std::string, 4> quick;
};

struct Report
{
    std::vector<std::pair<uint32_t, uint32_t>> idmap;
    std::vector<uint32_t> hostIds, donorIds, dropped;
    uint32_t icntOld = 0, icntNew = 0;
    std::vector<std::string> namesAdded;
    std::vector<std::string> log;
};

auto u32at(const std::string &b, size_t p) -> uint32_t;
auto crc32(const char *d, size_t n, uint32_t seed = 0) -> uint32_t;
auto find_section(const std::string &b, const std::string &name) -> size_t;
auto parse(const std::string &raw, bool recordTape = true) -> Parsed;
auto parse_expected(const std::string &raw, bool recordTape = true) -> std::expected<Parsed, ParseErr>;
auto character(const std::string &raw, const Parsed &P) -> Char;
auto splice(const std::string &host, const Parsed &hPIn, const std::string &donor, const Parsed &dP, const Opt &o,
            Report &rep) -> std::string;
auto splice(const std::string &host, const std::string &donor, const Opt &o, Report &rep) -> std::string;
auto patch_pos(std::vector<uint8_t> &raw, size_t atPos, const float xyz[3]) -> bool;
auto patch_pos(std::string &raw, size_t atPos, const float xyz[3]) -> bool;
// Quickslot sids of the player unit; an empty string is the engine's empty sid. False when the save does not parse.
auto read_quick(const std::string &raw, std::array<std::string, 4> &out) -> bool;
// Writes the four quickslots in place, adding names to the tail name table when the save lacks them, then re-parses
// and reads them back. On success `why` is "unchanged" or "patched"; on failure raw is left as it was and `why` says
// what was refused. `P` describes the save before the call: its name table is stale afterwards.
auto patch_quick(std::string &raw, const Parsed &P, const std::array<std::string, 4> &q, std::string &why) -> bool;
// Log word for a patch_quick result: fail, none (already equal) or patched.
inline auto quick_act(bool ok, const std::string &why) -> const char *
{
    return !ok ? "fail" : why == "unchanged" ? "none" : "patched";
}

// Who owns each player field after a joiner loads the host's world: the joiner's record restores it (carried) or it
// stays whatever the host save holds (host). One row per parser-visible player field; a field the parser starts to
// read must get a row.
enum class Owner : uint8_t
{
    carried,
    host
};
struct FieldRule
{
    const char *type;    // Char, Unit, Cont, or Region for a block the parser skips without naming its fields
    const char *members; // comma-separated member names of `type`
    Owner owner;
    const char *carriedBy; // comma-separated meta::EnvPlayer members, empty for host-owned rows
    const char *why;
};
auto coverage() -> std::span<const FieldRule>;
auto same_char(const Char &a, const Char &b, std::string &why) -> bool;
auto same_char_spliced(const Char &out, const Char &donor, const Char &host, const std::set<std::string> &questSids,
                       std::string &why) -> bool;

auto file_split(const std::string &file, uint32_t &rawSize, std::string &stream, std::string &err) -> bool;
auto file_wrap(const std::string &stream, uint32_t rawSize) -> std::string;
} // namespace s2m_savefile
