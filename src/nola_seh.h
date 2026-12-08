#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace nola::seh
{
    __declspec(noinline) inline bool rd_seh(const void* p, void* out, size_t n)
    {
        __try
        {
            std::memcpy(out, p, n);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    __declspec(noinline) inline bool wr_seh(void* p, const void* in, size_t n)
    {
        __try
        {
            std::memcpy(p, in, n);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    __declspec(noinline) inline bool eq_seh(const uint8_t* p, const uint8_t* b, size_t n)
    {
        __try
        {
            return std::memcmp(p, b, n) == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    template <class T>
    __declspec(noinline) inline bool rd_val(const void* p, T& out)
    {
        static_assert(std::is_trivially_copyable_v<T>, "nola::seh::rd_val requires trivially copyable T");
        __try
        {
            std::memcpy(&out, p, sizeof(T));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    template <class T>
    __declspec(noinline) inline bool wr_val(void* p, const T& in)
    {
        static_assert(std::is_trivially_copyable_v<T>, "nola::seh::wr_val requires trivially copyable T");
        __try
        {
            std::memcpy(p, &in, sizeof(T));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

using nola::seh::eq_seh;
using nola::seh::rd_seh;
using nola::seh::rd_val;
using nola::seh::wr_seh;
using nola::seh::wr_val;
