#include "../../src/s2m_savefile.h"
#include "../../src/s2m_wsplice.h"

#include <cstdio>
#include <string>

using namespace s2m_savefile;

namespace
{
int g_n = 0, g_ok = 0;
auto check(bool c, const std::string &what) -> void
{
    ++g_n;
    if (c)
        ++g_ok;
    std::printf("%s %s\n", c ? "ok  " : "FAIL", what.c_str());
}

// Identity codec that records whether the decoder was reached at all.
auto identity(bool &called) -> s2m_wsplice::Codec
{
    s2m_wsplice::Codec c;
    c.dec = [&called](const std::string &st, uint32_t rs, std::string &raw, std::string &err) -> bool {
        called = true;
        if (st.size() != rs)
        {
            err = "identity size";
            return false;
        }
        raw = st;
        return true;
    };
    c.enc = [](const std::string &raw, std::string &st, std::string &) -> bool {
        st = raw;
        return true;
    };
    return c;
}

auto raw_save(size_t n) -> std::string
{
    std::string raw(n, '\0');
    raw[0] = (char)kVersion;
    return raw;
}
} // namespace

auto main() -> int
{
    {
        bool called = false;
        auto c = identity(called);
        std::string f = file_wrap(std::string(8, 'x'), 0xFFFFFFFFu);
        std::string raw, err;
        bool rej = !s2m_wsplice::decode(f, c, raw, err);
        check(rej && !called && err.find("cap") != std::string::npos,
              "4 GiB raw header refused before the decoder: " + err);
    }
    {
        bool called = false;
        auto c = identity(called);
        std::string big = raw_save((256u << 20) + 1);
        std::string f = file_wrap(big, (uint32_t)big.size());
        std::string raw, err;
        bool rej = !s2m_wsplice::decode(f, c, raw, err);
        check(rej && !called && err.find("cap") != std::string::npos,
              "just above the 256 MiB cap refused before the decoder: " + err);
    }
    {
        bool called = false;
        auto c = identity(called);
        std::string big = raw_save(23u << 20);
        std::string f = file_wrap(big, (uint32_t)big.size());
        std::string raw, err;
        bool ok = s2m_wsplice::decode(f, c, raw, err);
        check(ok && called && raw.size() == big.size() && err.empty(), "normal 23 MiB raw save still decodes");
    }
    {
        bool called = false;
        auto c = identity(called);
        auto r = s2m_wsplice::decode_expected(file_wrap(std::string(8, 'x'), 0xFFFFFFFFu), c);
        check(!r && r.error().code == s2m_wsplice::ErrCode::BadSize && !called,
              "typed: 4 GiB raw header is BadSize before the decoder");
    }
    {
        bool called = false;
        auto c = identity(called);
        auto r = s2m_wsplice::decode_expected("junk", c);
        check(!r && r.error().code == s2m_wsplice::ErrCode::BadFrame && !called,
              "typed: non-frame input is BadFrame before the decoder");
    }
    {
        bool called = false;
        auto c = identity(called);
        auto r = s2m_wsplice::decode_expected(file_wrap(std::string(16, '\0'), 16), c);
        check(!r && r.error().code == s2m_wsplice::ErrCode::BadVersion && called,
              "typed: raw without a save version is BadVersion after the decoder");
    }
    {
        s2m_wsplice::Codec c;
        c.dec = [](const std::string &, uint32_t, std::string &, std::string &err) -> bool {
            err = "boom";
            return false;
        };
        auto r = s2m_wsplice::decode_expected(file_wrap(std::string(16, 'x'), 16), c);
        check(!r && r.error().code == s2m_wsplice::ErrCode::CodecFailed && r.error().detail == "boom",
              "typed: codec failure is CodecFailed and keeps its detail");
    }
    std::printf("wsplice cap: %d pass, %d fail\n", g_ok, g_n - g_ok);
    return g_ok == g_n ? 0 : 1;
}
