#pragma once
// Oodle Kraken codec for the offline save tools, loaded from an externally supplied oo2core DLL.
#include "../../src/s2m_wsplice.h"

#include <Windows.h>

#include <string>

namespace oodle_codec
{
using CompFn = intptr_t(__stdcall *)(int, const void *, intptr_t, void *, int, const void *, const void *, const void *,
                                     void *, intptr_t);
using DecFn = intptr_t(__stdcall *)(const void *, intptr_t, void *, intptr_t, int, int, int, void *, intptr_t, void *,
                                    void *, void *, intptr_t, int);
using BoundFn = intptr_t(__stdcall *)(int, intptr_t);

inline CompFn g_comp = nullptr;
inline DecFn g_dec = nullptr;
inline BoundFn g_bound = nullptr;

inline auto load(const char *dll) -> bool
{
    HMODULE m = LoadLibraryA(dll);
    if (!m)
        return false;
    g_comp = reinterpret_cast<CompFn>(GetProcAddress(m, "OodleLZ_Compress"));
    g_dec = reinterpret_cast<DecFn>(GetProcAddress(m, "OodleLZ_Decompress"));
    g_bound = reinterpret_cast<BoundFn>(GetProcAddress(m, "OodleLZ_GetCompressedBufferSizeNeeded"));
    return g_comp && g_dec && g_bound;
}

inline auto codec() -> s2m_wsplice::Codec
{
    s2m_wsplice::Codec c;
    c.dec = [](const std::string &st, uint32_t rs, std::string &raw, std::string &err) -> bool {
        raw.assign(rs, '\0');
        intptr_t n =
            g_dec(st.data(), (intptr_t)st.size(), raw.data(), rs, 1, 0, 0, nullptr, 0, nullptr, nullptr, nullptr, 0, 3);
        if (n != (intptr_t)rs)
        {
            err = "oo2core decode " + std::to_string(n);
            return false;
        }
        return true;
    };
    c.enc = [](const std::string &raw, std::string &st, std::string &err) -> bool {
        intptr_t cap = g_bound(8, (intptr_t)raw.size());
        st.assign((size_t)cap, '\0');
        intptr_t n = g_comp(8, raw.data(), (intptr_t)raw.size(), st.data(), 3, nullptr, nullptr, nullptr, nullptr, 0);
        if (n <= 0 || n > cap)
        {
            err = "oo2core encode " + std::to_string(n);
            return false;
        }
        st.resize((size_t)n);
        return true;
    };
    return c;
}
} // namespace oodle_codec
