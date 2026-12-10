#include "s2m_text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace nola_text;

static int g_fail = 0;
static int g_n = 0;

static void check(bool ok, const std::string &what)
{
    ++g_n;
    if (!ok)
        ++g_fail;
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", what.c_str());
}

static std::vector<std::string> holes(const std::string &s)
{
    std::vector<std::string> o;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '{')
        {
            size_t e = s.find('}', i + 1);
            if (e == std::string::npos)
            {
                o.push_back("{unclosed");
                break;
            }
            o.push_back(s.substr(i, e - i + 1));
            i = e;
        }
    }
    std::sort(o.begin(), o.end());
    return o;
}

static bool has_printf_spec(const std::string &s)
{
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] != '%')
            continue;
        size_t j = i + 1;
        while (j < s.size() && std::strchr("-+ #0123456789.", s[j]) != nullptr)
            ++j;
        if (j + 1 < s.size() && ((s[j] == 'l' && s[j + 1] == 'l') || (s[j] == 'h' && s[j + 1] == 'h')))
            j += 2;
        else if (j < s.size() && (s[j] == 'l' || s[j] == 'h' || s[j] == 'z'))
            ++j;
        if (j < s.size() && ((s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z')))
            return true;
    }
    return false;
}

static bool valid_utf8(const char *p)
{
    const auto *u = reinterpret_cast<const unsigned char *>(p);
    const size_t len = std::strlen(p);
    for (size_t i = 0; i < len; ++i)
    {
        unsigned char c = u[i];
        if (c < 0x80)
            continue;
        size_t n = 0;
        if ((c & 0xE0) == 0xC0)
            n = 1;
        else if ((c & 0xF0) == 0xE0)
            n = 2;
        else if ((c & 0xF8) == 0xF0)
            n = 3;
        else
            return false;
        if (i + n >= len)
            return false;
        for (size_t k = 1; k <= n; ++k)
            if ((u[i + k] & 0xC0) != 0x80)
                return false;
        i += n;
    }
    return true;
}

static std::wstring g_probeLang;
static std::wstring probe()
{
    return g_probeLang;
}

int main()
{
    check(kLangCount == 17, "table: 17 bundled languages");
    check(kCount >= 91, "table: has " + std::to_string(kCount) + " ids");

    std::set<std::string> ids;
    const std::set<std::string> cognates = {"menu_title", "popup_ok"};
    int bad = 0;
    for (size_t i = 0; i < kCount; ++i)
    {
        const Row &r = kRows[i];
        bool dup = !ids.insert(r.id).second;
        bool empty = false;
        bool pe = false;
        bool pct = false;
        bool utf = false;
        bool copy = false;
        const auto base_h = holes(r.t[0]);
        for (size_t l = 0; l < kLangCount; ++l)
        {
            if (!r.t[l] || !r.t[l][0])
                empty = true;
            if (r.t[l] && !valid_utf8(r.t[l]))
                utf = true;
            if (r.t[l] && has_printf_spec(r.t[l]))
                pct = true;
            if (l > 0 && r.t[l])
            {
                if (holes(r.t[l]) != base_h)
                    pe = true;
                if (!cognates.count(r.id) && std::string(r.t[0]) == r.t[l])
                    copy = true;
            }
        }
        if (dup || empty || pe || pct || utf || copy)
        {
            ++bad;
            check(false, std::string("id ") + r.id + (dup ? " duplicate" : "") + (empty ? " missing language" : "") +
                             (pe ? " placeholders differ" : "") + (pct ? " printf specifier banned" : "") +
                             (copy ? " untranslated copy of en" : "") + (utf ? " bad UTF-8" : ""));
        }
    }
    check(bad == 0,
          "all 91+ ids across all 17 langs: non-empty, valid UTF-8, 0 printf %, 100% {key} parity, translated");

    check(std::string(get(T::menu_host, Lang::en)) == "Host co-op" &&
              std::string(get(T::menu_host, Lang::pt)) == "Hospedar co-op" &&
              std::string(get(T::menu_host, Lang::es)) == "Crear co-op",
          "get: menu_host in en/pt/es");
    check(std::string(kRows[static_cast<size_t>(T::qb_host_only)].id) == "qb_host_only",
          "enum value indexes its own row");
    check(find_id("menu_host") == T::menu_host && !find_id("does_not_exist").has_value(),
          "find_id resolves valid and rejects unknown ids");
    check(raw_en(T::menu_host) == "Host co-op", "raw_en returns English template");

    {
        bool tags_ok = true;
        for (size_t l = 0; l < kLangCount; ++l)
        {
            auto lang = static_cast<Lang>(l);
            const char *tg = lang_tag(lang);
            const char *nm = lang_name(lang);
            if (!tg || !tg[0] || !nm || !nm[0] || lang_of(tg) != lang)
                tags_ok = false;
        }
        check(tags_ok, "lang_tag / lang_name / lang_of round-trip for all 17 languages");
    }

    {
        struct RV
        {
            T id;
            const char *name;
            int n_holes;
        };
        const RV rv[] = {
            {T::rev_down_item_die, "rev_down_item_die", 1},
            {T::rev_down_item_up, "rev_down_item_up", 1},
            {T::rev_down_prox_die, "rev_down_prox_die", 2},
            {T::rev_down_prox_up, "rev_down_prox_up", 2},
            {T::rev_down_item_notimer, "rev_down_item_notimer", 0},
            {T::rev_down_prox_notimer, "rev_down_prox_notimer", 1},
            {T::rev_prompt, "rev_prompt", 1},
            {T::rev_nomedkit, "rev_nomedkit", 1},
            {T::rev_sent, "rev_sent", 1},
            {T::rev_done, "rev_done", 0},
            {T::rev_being_revived, "rev_being_revived", 1},
            {T::rev_partner_bled_out, "rev_partner_bled_out", 1},
            {T::rev_all_down, "rev_all_down", 0},
            {T::coop_host_load_only, "coop_host_load_only", 0},
            {T::loot_in_use, "loot_in_use", 0},
            {T::npc_in_use, "npc_in_use", 0},
            {T::sleep_synced, "sleep_synced", 0},
            {T::travel_following_guide, "travel_following_guide", 0},
            {T::rev_partner, "rev_partner", 0},
            {T::stash_syncing_other, "stash_syncing_other", 0},
            {T::stash_in_use, "stash_in_use", 0},
            {T::stash_syncing, "stash_syncing", 0},
            {T::stash_opened_same_time, "stash_opened_same_time", 0},
            {T::stash_saving, "stash_saving", 0},
            {T::vault_restoring, "vault_restoring", 0},
        };
        for (const RV &v : rv)
        {
            const Row &r = kRows[static_cast<size_t>(v.id)];
            bool ok = std::string(r.id) == v.name;
            for (size_t l = 0; l < kLangCount; ++l)
                ok = ok && r.t[l][0] && static_cast<int>(holes(r.t[l]).size()) == v.n_holes;
            check(ok, std::string("text ") + v.name + " across 17 langs with " + std::to_string(v.n_holes) +
                          " placeholder(s)");
        }
    }

    // BCP-47 lang_of across all 18 locales + non-shipped / boundary fallbacks
    struct C
    {
        const char *l;
        Lang want;
    };
    const C cases[] = {
        {"en", Lang::en},
        {"en-US", Lang::en},
        {"en-GB", Lang::en},
        {"uk", Lang::uk},
        {"uk-UA", Lang::uk},
        {"  uk_UA \t", Lang::uk},
        {"ar", Lang::ar},
        {"ar-SA", Lang::ar},
        {"cs", Lang::cs},
        {"cs-CZ", Lang::cs},
        {"fr", Lang::fr},
        {"fr-FR", Lang::fr},
        {"de", Lang::de},
        {"de-DE", Lang::de},
        {"it", Lang::it},
        {"it-IT", Lang::it},
        {"ja", Lang::ja},
        {"ja-JP", Lang::ja},
        {"ko", Lang::ko},
        {"ko-KR", Lang::ko},
        {"pl", Lang::pl},
        {"pl-PL", Lang::pl},
        {"pt", Lang::pt},
        {"pt-BR", Lang::pt},
        {"pt_BR", Lang::pt},
        {"pt-PT", Lang::pt},
        {"PT-br", Lang::pt},
        {"ru", Lang::ru},
        {"ru-RU", Lang::ru},
        {"sr", Lang::sr},
        {"sr-Cyrl-RS", Lang::sr},
        {"sr-RS", Lang::sr},
        {"zh-Hans", Lang::zh_Hans},
        {"zh-Hans-CN", Lang::zh_Hans},
        {"zh-CN", Lang::zh_Hans},
        {"zh-SG", Lang::zh_Hans},
        {"zh", Lang::zh_Hans},
        {"zh-Latn", Lang::zh_Hans},
        {"zh-Hant", Lang::zh_Hant},
        {"zh-Hant-TW", Lang::zh_Hant},
        {"zh_Hant", Lang::zh_Hant},
        {"zh-TW", Lang::zh_Hant},
        {"zh-HK", Lang::zh_Hant},
        {"zh-MO", Lang::zh_Hant},
        {"es", Lang::es},
        {"es-ES", Lang::es},
        {"es-419", Lang::es},
        {"es-MX", Lang::es},
        {"ES-ar", Lang::es},
        {"tr", Lang::tr},
        {"tr-TR", Lang::tr},
        // Non-shipped & boundary fallbacks -> Lang::en
        {"", Lang::en},
        {"   ", Lang::en},
        {"sv", Lang::en},
        {"sv-SE", Lang::en},
        {"nl", Lang::en},
        {"nl-NL", Lang::en},
        {"p", Lang::en},
        {"e", Lang::en},
        {"est", Lang::en},
        {"ptx", Lang::en},
        {"ukr", Lang::en},
        {"deu", Lang::en},
    };
    for (const C &c : cases)
    {
        std::string n = c.l;
        std::wstring w(n.begin(), n.end());
        check(lang_of(n) == c.want && lang_of(w) == c.want,
              std::string("lang_of(\"") + c.l + "\") = " + lang_tag(c.want));
    }

    // force() + clear_force() resuming probe
    g_probeLang = L"uk-UA";
    set_probe(&probe);
    clear_force();
    check(cur() == Lang::uk, "probe: initial detection (uk-UA)");

    force(Lang::en);
    check(tx(T::menu_join) == "Join co-op", "tx: forced English");
    force(Lang::pt);
    check(tx(T::menu_join) == "Entrar no co-op", "tx: forced Portuguese");
    force(Lang::es);
    check(tx(T::menu_join) == "Unirse al co-op", "tx: forced Spanish");
    check(tx(T::menu_join, Lang::en) == "Join co-op", "tx: explicit language ignores forced language");

    // Probe must stay intact across force() and resume after clear_force()
    g_probeLang = L"ja-JP";
    g_last_ms.store(steady_ms() - 5000);
    check(cur() == Lang::es, "force: ignores probe while forced");
    clear_force();
    check(cur() == Lang::ja, "clear_force: immediately resumes probing without re-registering probe (ja-JP)");

    g_probeLang = L"es-419";
    check(cur() == Lang::ja, "probe: change inside refresh interval is not read yet");
    g_last_ms.store(steady_ms() - 5000);
    check(cur() == Lang::es, "probe: after interval new game language is read (es-419)");
    g_probeLang = L"";
    g_last_ms.store(steady_ms() - 5000);
    check(cur() == Lang::es, "probe: failed read keeps last language");
    g_probeLang = L"sv-SE";
    g_last_ms.store(steady_ms() - 5000);
    check(cur() == Lang::en, "probe: non-shipped locale (sv-SE) falls back to English");
    g_known.store(false);
    g_lang.store(static_cast<uint8_t>(Lang::pt));
    g_probeLang = L"";
    check(cur() == Lang::pt, "probe: before language is known a failed read keeps default");
    set_probe(nullptr);

    // Single-pass fmt (including adversarial nested placeholder injection)
    check(fmt(T::popup_full, Lang::en, {{"name", "Strelok"}, {"n", "2"}, {"max", "4"}}) ==
              "Strelok's channel is full (2/4 stalkers). No room for one more.",
          "fmt: standard multi-placeholder substitution");
    check(fmt("{name}: {why}", {{"name", "{why}"}, {"why", "BOOM"}}) == "{why}: BOOM",
          "fmt: single-pass does not re-expand substituted {why} in {name}");
    check(fmt(T::rev_down_prox_die, Lang::en, {{"rev", "{left}"}, {"left", "30"}}) ==
              "You are down! A partner staying near you for {left} s revives you. You die in 30 s",
          "fmt: single-pass does not re-expand {left} injected via {rev}");
    check(fmt("keep {unknown} and {ok}", {{"ok", "yes"}}) == "keep {unknown} and yes",
          "fmt: leaves unknown placeholder untouched");

    // Runtime overrides
    force(Lang::en);
    clear_overrides();
    check(tx(T::menu_host) == "Host co-op", "overrides: baseline bundled text");
    set_overrides({{T::menu_host, "Zone Host Override"}, {T::say_fail, "Broken: {why}"}});
    check(tx(T::menu_host) == "Zone Host Override", "overrides: tx(id) returns active override");
    check(tx(T::menu_host, Lang::en) == "Host co-op", "overrides: tx(id, Lang) ignores active override");
    check(tx(T::menu_join) == "Join co-op", "overrides: non-overridden id falls back to bundled text");
    check(fmt(T::say_fail, {{"why", "static"}}) == "Broken: static", "overrides: fmt(id, args) uses active override");
    clear_overrides();
    check(tx(T::menu_host) == "Host co-op", "overrides: clear_overrides restores bundled text");

    std::printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
