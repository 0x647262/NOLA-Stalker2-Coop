#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nola_text
{
enum class Lang : uint8_t
{
    en = 0,
    uk,
    ar,
    cs,
    fr,
    de,
    it,
    ja,
    ko,
    pl,
    pt,
    ru,
    sr,
    zh_Hans,
    zh_Hant,
    es,
    tr
};

inline constexpr size_t kLangCount = 17;

enum class T : uint16_t
{
#define X(id, en, uk, ar, cs, fr, de, it, ja, ko, pl, pt, ru, sr, zh_Hans, zh_Hant, es, tr) id,
#include "s2m_text_tab.inc"
#undef X
    count_
};

struct Row
{
    const char *id;
    const char *t[kLangCount];
};

inline constexpr size_t kCount = static_cast<size_t>(T::count_);

#ifdef NOLA_TEXT_EXTERN
const Row *rows() noexcept;
#else
inline constexpr Row kRows[] = {
#define X(id, en, uk, ar, cs, fr, de, it, ja, ko, pl, pt, ru, sr, zh_Hans, zh_Hant, es, tr)                            \
    {#id, {en, uk, ar, cs, fr, de, it, ja, ko, pl, pt, ru, sr, zh_Hans, zh_Hant, es, tr}},
#include "s2m_text_tab.inc"
#undef X
};
static_assert(sizeof(kRows) / sizeof(kRows[0]) == kCount, "text table and enum out of step");

inline const Row *rows() noexcept
{
    return kRows;
}
#endif

namespace detail
{
inline bool is_ascii_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

inline bool has_prefix_tag(std::string_view s, std::string_view prefix)
{
    return s == prefix || (s.size() > prefix.size() && s.substr(0, prefix.size()) == prefix && s[prefix.size()] == '-');
}

struct OverrideStore
{
    std::mutex mtx;
    std::array<std::string, kCount> table{};
    std::atomic<bool> active{false};
};

inline OverrideStore &overrides()
{
    static OverrideStore s;
    return s;
}
} // namespace detail

inline Lang lang_of(std::string_view tag)
{
    while (!tag.empty() && detail::is_ascii_space(tag.front()))
        tag.remove_prefix(1);
    while (!tag.empty() && detail::is_ascii_space(tag.back()))
        tag.remove_suffix(1);
    if (tag.empty())
        return Lang::en;

    std::string s;
    s.reserve(tag.size());
    for (char c : tag)
    {
        if (c == '_')
            c = '-';
        else if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + ('a' - 'A'));
        s.push_back(c);
    }

    if (detail::has_prefix_tag(s, "zh-hant") || detail::has_prefix_tag(s, "zh-tw") ||
        detail::has_prefix_tag(s, "zh-hk") || detail::has_prefix_tag(s, "zh-mo"))
        return Lang::zh_Hant;

    if (detail::has_prefix_tag(s, "zh-hans") || detail::has_prefix_tag(s, "zh-cn") ||
        detail::has_prefix_tag(s, "zh-sg") || detail::has_prefix_tag(s, "zh"))
        return Lang::zh_Hans;

    if (s.size() >= 2 && (s.size() == 2 || s[2] == '-'))
    {
        std::string_view p(s.data(), 2);
        if (p == "en")
            return Lang::en;
        if (p == "uk")
            return Lang::uk;
        if (p == "ar")
            return Lang::ar;
        if (p == "cs")
            return Lang::cs;
        if (p == "fr")
            return Lang::fr;
        if (p == "de")
            return Lang::de;
        if (p == "it")
            return Lang::it;
        if (p == "ja")
            return Lang::ja;
        if (p == "ko")
            return Lang::ko;
        if (p == "pl")
            return Lang::pl;
        if (p == "pt")
            return Lang::pt;
        if (p == "ru")
            return Lang::ru;
        if (p == "sr")
            return Lang::sr;
        if (p == "es")
            return Lang::es;
        if (p == "tr")
            return Lang::tr;
    }
    return Lang::en;
}

inline Lang lang_of(std::wstring_view tag)
{
    std::string ascii;
    ascii.reserve(tag.size());
    for (wchar_t c : tag)
        ascii.push_back((c >= 0 && c <= 0x7F) ? static_cast<char>(c) : '?');
    return lang_of(std::string_view(ascii));
}

inline const char *lang_tag(Lang l)
{
    static constexpr const char *kTags[kLangCount] = {"en", "uk", "ar", "cs", "fr",      "de",      "it", "ja", "ko",
                                                      "pl", "pt", "ru", "sr", "zh-hans", "zh-hant", "es", "tr"};
    size_t i = static_cast<size_t>(l);
    return i < kLangCount ? kTags[i] : "en";
}

inline const char *lang_name(Lang l)
{
    static constexpr const char *kNames[kLangCount] = {"English",
                                                       "Ukrainian",
                                                       "Arabic",
                                                       "Czech",
                                                       "French",
                                                       "German",
                                                       "Italian",
                                                       "Japanese",
                                                       "Korean",
                                                       "Polish",
                                                       "Portuguese",
                                                       "Russian",
                                                       "Serbian",
                                                       "Chinese (Simplified)",
                                                       "Chinese (Traditional)",
                                                       "Spanish",
                                                       "Turkish"};
    size_t i = static_cast<size_t>(l);
    return i < kLangCount ? kNames[i] : "English";
}

inline const char *get(T id, Lang l)
{
    size_t idx = static_cast<size_t>(id);
    if (idx >= kCount)
        return "";
    size_t li = static_cast<size_t>(l);
    if (li >= kLangCount)
        li = 0;
    const Row *tab = rows();
    const char *s = tab[idx].t[li];
    return (s && s[0]) ? s : tab[idx].t[0];
}

inline std::string_view raw_en(T id)
{
    size_t idx = static_cast<size_t>(id);
    return idx < kCount ? std::string_view(rows()[idx].t[0]) : std::string_view{};
}

inline std::optional<T> find_id(std::string_view id)
{
    const Row *tab = rows();
    for (size_t i = 0; i < kCount; ++i)
    {
        if (id == tab[i].id)
            return static_cast<T>(i);
    }
    return std::nullopt;
}

using Probe = std::wstring (*)();

inline std::atomic<uint8_t> g_lang{0};
inline std::atomic<bool> g_known{false};
inline std::atomic<bool> g_forced{false};
inline std::atomic<Probe> g_probe{nullptr};
inline std::atomic<int64_t> g_last_ms{0};

inline void set_probe(Probe p)
{
    g_probe.store(p, std::memory_order_release);
}

inline void force(Lang l)
{
    g_lang.store(static_cast<uint8_t>(l), std::memory_order_release);
    g_known.store(true, std::memory_order_release);
    g_forced.store(true, std::memory_order_release);
}

inline void clear_force()
{
    g_forced.store(false, std::memory_order_release);
    g_known.store(false, std::memory_order_release);
    g_last_ms.store(0, std::memory_order_release);
}

inline int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline void refresh()
{
    if (g_forced.load(std::memory_order_acquire))
        return;
    Probe p = g_probe.load(std::memory_order_acquire);
    if (!p)
        return;
    int64_t now = steady_ms();
    if (g_known.load(std::memory_order_acquire) && now - g_last_ms.load(std::memory_order_acquire) < 2000)
        return;
    g_last_ms.store(now, std::memory_order_release);
    std::wstring l = p();
    if (l.empty())
        return;
    g_lang.store(static_cast<uint8_t>(lang_of(l)), std::memory_order_release);
    g_known.store(true, std::memory_order_release);
}

inline Lang cur()
{
    refresh();
    return static_cast<Lang>(g_lang.load(std::memory_order_acquire));
}

inline void set_overrides(const std::vector<std::pair<T, std::string>> &items)
{
    auto &st = detail::overrides();
    std::lock_guard<std::mutex> lk(st.mtx);
    for (auto &s : st.table)
        s.clear();
    bool any = false;
    for (const auto &kv : items)
    {
        size_t idx = static_cast<size_t>(kv.first);
        if (idx < kCount && !kv.second.empty())
        {
            st.table[idx] = kv.second;
            any = true;
        }
    }
    st.active.store(any, std::memory_order_release);
}

inline void clear_overrides()
{
    auto &st = detail::overrides();
    std::lock_guard<std::mutex> lk(st.mtx);
    for (auto &s : st.table)
        s.clear();
    st.active.store(false, std::memory_order_release);
}

inline std::string tx(T id)
{
    Lang l = cur();
    size_t idx = static_cast<size_t>(id);
    if (idx < kCount)
    {
        auto &st = detail::overrides();
        if (st.active.load(std::memory_order_acquire))
        {
            std::lock_guard<std::mutex> lk(st.mtx);
            if (!st.table[idx].empty())
                return st.table[idx];
        }
    }
    return get(id, l);
}

inline std::string tx(T id, Lang l)
{
    return get(id, l);
}

inline std::string fmt(std::string_view tmpl, std::initializer_list<std::pair<std::string_view, std::string>> args)
{
    std::string out;
    out.reserve(tmpl.size() + 32);
    size_t i = 0;
    while (i < tmpl.size())
    {
        if (tmpl[i] == '{')
        {
            size_t close = tmpl.find('}', i + 1);
            if (close != std::string_view::npos)
            {
                std::string_view key = tmpl.substr(i + 1, close - i - 1);
                const std::string *found = nullptr;
                for (const auto &kv : args)
                {
                    if (kv.first == key)
                    {
                        found = &kv.second;
                        break;
                    }
                }
                if (found)
                {
                    out.append(*found);
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(tmpl[i]);
        ++i;
    }
    return out;
}

inline std::string fmt(T id, std::initializer_list<std::pair<std::string_view, std::string>> args)
{
    return fmt(tx(id), args);
}

inline std::string fmt(T id, Lang l, std::initializer_list<std::pair<std::string_view, std::string>> args)
{
    return fmt(tx(id, l), args);
}
} // namespace nola_text
