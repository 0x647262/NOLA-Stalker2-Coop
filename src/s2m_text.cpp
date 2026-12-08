#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "s2x.h"
#include "s2m_text.h"

namespace
{
    std::wstring g_seen;

    std::string_view trim_ascii(std::string_view s)
    {
        while (!s.empty() && nola_text::detail::is_ascii_space(s.front())) s.remove_prefix(1);
        while (!s.empty() && nola_text::detail::is_ascii_space(s.back())) s.remove_suffix(1);
        return s;
    }

    std::string sanitize_tag(std::string_view raw)
    {
        raw = trim_ascii(raw);
        if (raw.empty() || raw.size() > 32) return {};
        std::string out;
        out.reserve(raw.size());
        for (char c : raw)
        {
            if (c == '_') c = '-';
            else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')
                out.push_back(c);
            else
                return {};
        }
        return out;
    }

    std::string lf_q(std::string_view s)
    {
        if (s.empty()) return "\"\"";
        bool need = false;
        for (unsigned char c : s)
            if (c <= ' ' || c == '"' || c == '\\') { need = true; break; }
        if (!need) return std::string(s);
        std::string o;
        o.reserve(s.size() + 2);
        o.push_back('"');
        for (unsigned char c : s)
        {
            if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back((char)c); }
            else if (c == '\n') o += "\\n";
            else if (c == '\r') o += "\\r";
            else if (c == '\t') o += "\\t";
            else o.push_back((char)c);
        }
        o.push_back('"');
        return o;
    }

    std::string wide_to_ascii_tag(std::wstring_view w)
    {
        std::string out;
        out.reserve(w.size());
        for (wchar_t c : w)
            out.push_back((c > 0 && c <= 0x7F) ? static_cast<char>(c) : '?');
        return out;
    }

    std::vector<std::string> extract_placeholders(std::string_view s)
    {
        std::vector<std::string> ph;
        for (size_t i = 0; i < s.size(); ++i)
        {
            if (s[i] != '{') continue;
            size_t j = i + 1;
            while (j < s.size() && s[j] >= 'a' && s[j] <= 'z') ++j;
            if (j > i + 1 && j < s.size() && s[j] == '}')
            {
                ph.emplace_back(s.substr(i, j - i + 1));
                i = j;
            }
        }
        std::sort(ph.begin(), ph.end());
        return ph;
    }

    void parse_overlay_file(const std::string& tag, std::array<std::string, nola_text::kCount>& merged)
    {
        if (tag.empty()) return;
        std::wstring wtag(tag.begin(), tag.end());
        std::string content;
        if (!x0::read_text(x0::bridge_file(L"texts\\" + wtag + L".tsv"), content)) return;

        std::string_view sv(content);
        if (sv.size() >= 3 && static_cast<unsigned char>(sv[0]) == 0xEF &&
            static_cast<unsigned char>(sv[1]) == 0xBB && static_cast<unsigned char>(sv[2]) == 0xBF)
            sv.remove_prefix(3);

        size_t pos = 0;
        while (pos < sv.size())
        {
            size_t nl = sv.find('\n', pos);
            std::string_view line = (nl == std::string_view::npos) ? sv.substr(pos) : sv.substr(pos, nl - pos);
            pos = (nl == std::string_view::npos) ? sv.size() : nl + 1;
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (trim_ascii(line).empty()) continue;
            if (line.front() == '#') continue;

            size_t tab = line.find('\t');
            if (tab == std::string_view::npos) continue;
            std::string_view id = trim_ascii(line.substr(0, tab));
            std::string_view text = line.substr(tab + 1);
            if (id.empty() || id == "id") continue;
            if (trim_ascii(text).empty()) continue;

            auto tid = nola_text::find_id(id);
            if (!tid) continue;

            if (extract_placeholders(nola_text::raw_en(*tid)) != extract_placeholders(text))
            {
                std::string idStr(id);
                x0::logf(x0::LogLevel::Warn, "text.override_bad_ph file=%s.tsv id=%s", tag.c_str(), idStr.c_str());
                continue;
            }
            merged[static_cast<size_t>(*tid)] = std::string(text);
        }
    }

    void load_overlays_for(std::string_view exactTag, nola_text::Lang lang)
    {
        std::string primary = nola_text::lang_tag(lang);
        std::string exact = sanitize_tag(exactTag);

        std::array<std::string, nola_text::kCount> merged{};
        parse_overlay_file(primary, merged);
        if (!exact.empty() && exact != primary)
            parse_overlay_file(exact, merged);

        std::vector<std::pair<nola_text::T, std::string>> items;
        for (size_t i = 0; i < nola_text::kCount; ++i)
        {
            if (!merged[i].empty())
                items.emplace_back(static_cast<nola_text::T>(i), std::move(merged[i]));
        }

        if (!items.empty())
        {
            nola_text::set_overrides(items);
            x0::logf("text.overrides_loaded count=%zu tag=%s", items.size(), exact.empty() ? primary.c_str() : exact.c_str());
        }
        else
        {
            nola_text::clear_overrides();
        }
    }

    std::wstring probe()
    {
        if (!x0::on_game_thread()) return {};
        x0::Ref k = x0::find_path(L"/Script/Engine.Default__KismetInternationalizationLibrary");
        if (!k) return {};
        x0::Call c(k, L"GetCurrentLanguage");
        if (!c.ok() || !c.run()) return {};
        std::wstring l = c.rs();
        if (!l.empty() && l != g_seen)
        {
            g_seen = l;
            nola_text::Lang lang = nola_text::lang_of(l);
            std::string rawTag = wide_to_ascii_tag(l);
            x0::logf("text.game_lang raw=%s lang=%s tag=%s", lf_q(rawTag).c_str(), lf_q(nola_text::lang_name(lang)).c_str(), nola_text::lang_tag(lang));
            load_overlays_for(rawTag, lang);
        }
        return l;
    }

    void apply_lang_flag(std::string_view raw)
    {
        std::string_view trimmed = trim_ascii(raw);
        std::string lower;
        lower.reserve(trimmed.size());
        for (char c : trimmed)
            lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c);

        if (lower.empty() || lower == "auto")
        {
            g_seen.clear();
            nola_text::clear_overrides();
            nola_text::clear_force();
            nola_text::refresh();
            x0::log("text.lang mode=auto");
            return;
        }

        nola_text::Lang lang = nola_text::lang_of(trimmed);
        nola_text::force(lang);
        load_overlays_for(trimmed, lang);
        x0::logf("text.lang mode=forced raw=%s lang=%s tag=%s", lf_q(trimmed).c_str(), lf_q(nola_text::lang_name(lang)).c_str(), nola_text::lang_tag(lang));
    }

    void text_init()
    {
        nola_text::set_probe(&probe);
        x0::on_flag(x0::Mod::x0, "lang", [](const std::string&, const x0::Val&, const x0::Val& after) {
            apply_lang_flag(after.str());
        });
        apply_lang_flag(x0::fs("lang", "auto"));
    }

    x0::ModReg g_textReg(x0::Mod::x0, "text", &text_init);
}
