#include "s2m_wsplice.h"

#include <algorithm>
#include <exception>

#include "s2m_strip.h"

namespace s2m_wsplice
{
using namespace s2m_savefile;

// Current raw saves measure 21.5-23.0 MiB; 256 MiB leaves ~11x headroom and keeps a
// crafted header from forcing a multi-GiB allocation in the codec.
constexpr uint32_t kMaxRawSize = 256u * 1024u * 1024u;

namespace
{
bool plausible_version(uint32_t v)
{
    return known_version(v) || (v >= 0xBF && v <= 0x1FF);
}

auto decode_impl(const std::string &file, const Codec &c, bool allowUnknownVer) -> std::expected<std::string, Err>
{
    uint32_t rs = 0;
    std::string st, err;
    if (!file_split(file, rs, st, err))
        return std::unexpected(Err{ErrCode::BadFrame, err});
    if (rs < kMinRawBytes)
        return std::unexpected(Err{ErrCode::BadSize, "raw size " + std::to_string(rs)});
    if (rs > kMaxRawSize)
        return std::unexpected(Err{ErrCode::BadSize, "raw size " + std::to_string(rs) + " above the " +
                                                         std::to_string(kMaxRawSize) + " B cap"});
    std::string raw;
    if (!c.dec || !c.dec(st, rs, raw, err))
        return std::unexpected(Err{ErrCode::CodecFailed, err.empty() ? "decode failed" : err});
    if (raw.size() != rs)
        return std::unexpected(Err{ErrCode::DecodedSizeMismatch,
                                   "decoded " + std::to_string(raw.size()) + " B, header says " + std::to_string(rs)});
    const uint32_t ver = u32at(raw, 0);
    if (!known_version(ver) && !(allowUnknownVer && plausible_version(ver)))
        return std::unexpected(Err{ErrCode::BadVersion, "raw does not start with the save version"});
    return raw;
}
} // namespace

auto decode_expected(const std::string &file, const Codec &c) -> std::expected<std::string, Err>
{
    return decode_impl(file, c, false);
}

auto encode_expected(const std::string &raw, const Codec &c) -> std::expected<std::string, Err>
{
    std::string st, err;
    if (!c.enc || !c.enc(raw, st, err))
        return std::unexpected(Err{ErrCode::CodecFailed, err.empty() ? "encode failed" : err});
    if (st.empty())
        return std::unexpected(Err{ErrCode::EncoderEmpty, "encoder returned nothing"});
    std::string back;
    if (!c.dec || !c.dec(st, (uint32_t)raw.size(), back, err))
        return std::unexpected(
            Err{ErrCode::CodecFailed, "read-back decode: " + (err.empty() ? std::string("decoder unavailable") : err)});
    if (back != raw)
        return std::unexpected(Err{ErrCode::ReadBackMismatch, "read-back differs from the spliced raw"});
    return file_wrap(st, (uint32_t)raw.size());
}

auto decode(const std::string &file, const Codec &c, std::string &raw, std::string &err) -> bool
{
    auto r = decode_expected(file, c);
    if (!r)
    {
        err = r.error().detail;
        return false;
    }
    raw = std::move(*r);
    return true;
}

auto encode(const std::string &raw, const Codec &c, std::string &file, std::string &err) -> bool
{
    auto r = encode_expected(raw, c);
    if (!r)
    {
        err = r.error().detail;
        return false;
    }
    file = std::move(*r);
    return true;
}

auto run_raw(const std::string &rc, const std::string &worldFile, const Codec &c, const Opt &o, bool fresh, Out &out,
             std::string &raw, std::string &err) -> bool
{
    auto invStr = [](const Char &ch) -> std::string {
        std::vector<std::string> v;
        v.reserve(ch.items.size());
        for (auto &it : ch.items)
            v.push_back(it.sid + "x" + std::to_string(it.count));
        std::sort(v.begin(), v.end());
        std::string s;
        size_t n = 0;
        for (; n < v.size() && n < 40; ++n)
            s += (n ? "," : "") + v[n];
        if (v.size() > 40)
            s += ",...(" + std::to_string(v.size() - 40) + " more)";
        return s;
    };
    std::string rw, e;
    auto hostWorld = decode_impl(worldFile, c, fresh);
    if (!hostWorld)
    {
        err = "host world: " + hostWorld.error().detail;
        return false;
    }
    rw = std::move(*hostWorld);
    const uint32_t worldVer = u32at(rw, 0);
    const bool unknownVer = !known_version(worldVer);
    out.clientRaw = rc.size();
    out.worldRaw = rw.size();
    if (o.strip)
    {
        s2m_strip::Report sr;
        int sc = s2m_strip::strip(rw, sr, e);
        if (sc == s2m_strip::kParse && (worldVer == kVersionU21 || (fresh && unknownVer)))
            out.strip = unknownVer ? "not stripped (unknown save version, passthrough)"
                                   : "not stripped (save version be, " + e + ")";
        else if (sc != s2m_strip::kOk)
        {
            if (fresh && unknownVer)
            {
                out.strip = "not stripped (unknown save version, passthrough: " + e + ")";
            }
            else
            {
                err = "puppet strip refused the host world (" + std::to_string(sc) + "): " + e;
                return false;
            }
        }
        else
        {
            out.strip = sr.summary();
            out.stripIn = sr.inSize;
            out.stripOut = sr.outSize;
            rw = std::move(sr.raw);
        }
    }
    try
    {
        Parsed wP = parse(rw, false);
        Char wc = character(rw, wP);
        out.hostItems = wc.items.size();
        out.hostMoney = wc.money;
        out.hostInv = invStr(wc);
        if (fresh)
        {
            if (o.hasOverridePos && wP.unit.atPos > 0)
                s2m_savefile::patch_pos(rw, wP.unit.atPos, o.overridePos);
            if (o.hasQuick)
            {
                const bool ok = s2m_savefile::patch_quick(rw, wP, o.quick, out.quickWhy);
                out.quickAct = s2m_savefile::quick_act(ok, out.quickWhy);
            }
            out.items = wc.items.size();
            out.money = wc.money;
            raw = std::move(rw);
        }
        else
        {
            Parsed dP = parse(rc, true);
            raw = splice(rw, wP, rc, dP, o, out.rep);
            Parsed oP = parse(raw, false);
            Char oc = character(raw, oP), dc = character(rc, dP);
            if (!o.vitals)
                std::copy(std::begin(dc.u148), std::end(dc.u148), oc.u148);
            std::string why;
            const bool okChar = (o.keepHostQuestItems && !o.questSids.empty())
                                    ? same_char_spliced(oc, dc, wc, o.questSids, why)
                                    : same_char(oc, dc, why);
            if (!okChar)
            {
                err = "spliced character differs from the client's: " + why;
                return false;
            }
            out.items = oc.items.size();
            out.money = oc.money;
            out.clientItems = dc.items.size();
            out.clientMoney = dc.money;
            out.clientInv = invStr(dc);
            // Nothing is deleted by the splice: the donor container is
            // copied whole; count the remap misses so a lost reference is
            // visible instead of silent.
            for (auto &l : out.rep.log)
                if (l.find("has no mapping, kept") != std::string::npos)
                    ++out.remapMiss;
                else if (l.find("untracked donor id") != std::string::npos)
                    ++out.remapUntracked;
        }
    }
    catch (const Unk &x)
    {
        if (fresh)
        {
            if (out.strip.empty())
                out.strip = std::string("unknown save version passthrough (") + x.what() + ")";
            out.items = 0;
            out.money = 0;
            raw = std::move(rw);
        }
        else
        {
            err = std::string("splice: ") + x.what();
            return false;
        }
    }
    catch (const std::exception &x)
    {
        if (fresh && unknownVer)
        {
            if (out.strip.empty())
                out.strip = std::string("unknown save version passthrough (") + x.what() + ")";
            out.items = 0;
            out.money = 0;
            raw = std::move(rw);
        }
        else
        {
            err = std::string("splice: ") + x.what();
            return false;
        }
    }
    out.outRaw = raw.size();
    return true;
}

auto run(const std::string &clientFile, const std::string &worldFile, const Codec &c, const Opt &o, Out &out,
         std::string &err) -> bool
{
    std::string rc, raw, e;
    if (!decode(clientFile, c, rc, e))
    {
        err = "client save: " + e;
        return false;
    }
    if (!run_raw(rc, worldFile, c, o, false, out, raw, err))
        return false;
    if (!encode(raw, c, out.file, e))
    {
        err = "encode: " + e;
        return false;
    }
    return true;
}
} // namespace s2m_wsplice
