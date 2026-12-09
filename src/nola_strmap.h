#pragma once
// Transparent string/wstring hash & equality functors and unordered container aliases
// enabling zero-allocation lookups via std::string_view / const char* (C++20+).
// Pure STL — zero UE4SS or Windows dependencies.
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace nola
{
struct StringHash
{
    using is_transparent = void;
    size_t operator()(std::string_view s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }
    size_t operator()(const std::string &s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }
    size_t operator()(const char *s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }
};

struct StringEq
{
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept
    {
        return a == b;
    }
};

struct WStringHash
{
    using is_transparent = void;
    size_t operator()(std::wstring_view s) const noexcept
    {
        return std::hash<std::wstring_view>{}(s);
    }
    size_t operator()(const std::wstring &s) const noexcept
    {
        return std::hash<std::wstring_view>{}(s);
    }
    size_t operator()(const wchar_t *s) const noexcept
    {
        return std::hash<std::wstring_view>{}(s);
    }
};

struct WStringEq
{
    using is_transparent = void;
    bool operator()(std::wstring_view a, std::wstring_view b) const noexcept
    {
        return a == b;
    }
};

template <class V> using StrMap = std::unordered_map<std::string, V, StringHash, StringEq>;
using StrSet = std::unordered_set<std::string, StringHash, StringEq>;

template <class V> using WStrMap = std::unordered_map<std::wstring, V, WStringHash, WStringEq>;
using WStrSet = std::unordered_set<std::wstring, WStringHash, WStringEq>;
} // namespace nola
