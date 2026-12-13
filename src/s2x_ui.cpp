#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include <Windows.h>
#include "s2m_text.h"
#include "s2x_int.h"
#include "s2x_ui.h"
#include "s2x_tut_logic.h"
#include "s2x_uiq.h"
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <Unreal/FProperty.hpp>
#include <Unreal/FText.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectGlobals.hpp>

using namespace RC;
using namespace RC::Unreal;

namespace x0::in
{
namespace
{
struct Msg
{
    Ref w, tb, world;
    std::string txt;
};
std::unordered_map<int, Msg> &widgets()
{
    static std::unordered_map<int, Msg> m;
    return m;
}
int g_uiErr = 0;
int g_nextH = 0;

constexpr int kTextJustifyCenter = 1;
constexpr int kTextJustifyRight = 2;
constexpr int kSlateVisHitTestInvisible = 3;
constexpr int kToastZOrder = 1000;
constexpr float kToastDefaultY = 160.0f;
constexpr float kToastTopY = 320.0f;
constexpr double kCornerMarginX = 40.0;
constexpr float kCornerTopY = 110.0f;

using nola::lf_q;

void ui_log(const std::string &why)
{
    log_every(LogLevel::Warn, "x0.screen_text", 10.0, "ui.screen_text ok=0 why=" + lf_q(why));
}

void ui_exc(const char *op, std::string_view id)
{
    log_every(LogLevel::Warn, "x0.screen_text", 10.0,
              "ui.err ok=0 op=" + std::string(op) + " id=" + lf_q(id) + " err=exception");
}

Ref local_pc()
{
    for (const Ref &r : all_of(L"PlayerController"))
        if (call_b(r, L"IsLocalPlayerController", false))
            return r;
    return Ref{};
}

bool set_obj(UObject *self, const wchar_t *name, UObject *v)
{
    if (!self)
        return false;
    auto **p = self->GetValuePtrByPropertyNameInChain<UObject *>(name);
    if (!p)
        return false;
    *p = v;
    return true;
}

bool set_text(const Ref &tb, const std::string &txt)
{
    if (!tb)
        return false;
    int sz = FText::StaticSize();
    if (sz <= 0 || sz > 0x30)
        return false;
    FText ft(u2w(txt).c_str());
    alignas(8) uint8_t tmp[0x30]{};
    ft.CopyBorrowedTo(tmp);
    Call c(tb, L"SetText");
    c.raw(L"InText", tmp, sz);
    return c.run();
}

UObject *make(UClass *cls, UObject *outer)
{
    if (!cls || !outer)
        return nullptr;
    FStaticConstructObjectParameters P{cls, outer};
    return UObjectGlobals::StaticConstructObject(P);
}

enum class Place
{
    mid,
    top,
    corner
};

bool create(Msg &m, const std::string &txt, std::string &why, double y, Place place)
{
    Ref pc = local_pc();
    if (!pc)
    {
        why = "no_player_controller";
        return false;
    }
    auto *cU = static_cast<UClass *>(find_path(L"/Script/UMG.UserWidget").get());
    auto *cT = static_cast<UClass *>(find_path(L"/Script/UMG.WidgetTree").get());
    auto *cB = static_cast<UClass *>(find_path(L"/Script/UMG.TextBlock").get());
    if (!cU || !cT || !cB)
    {
        why = "missing_umg_classes";
        return false;
    }
    UObject *w = make(cU, pc.get());
    if (!w)
    {
        why = "user_widget_create_failed";
        return false;
    }
    UObject *tr = make(cT, w);
    if (!tr)
    {
        why = "widget_tree_create_failed";
        return false;
    }
    UObject *tb = make(cB, tr);
    if (!tb)
    {
        why = "text_block_create_failed";
        return false;
    }
    if (!set_obj(w, L"WidgetTree", tr) || !set_obj(tr, L"RootWidget", tb))
    {
        why = "widget_tree_prop_missing";
        return false;
    }
    Ref rw = Ref::of(w), rtb = Ref::of(tb);
    if (!set_text(rtb, txt))
    {
        why = "set_text_failed";
        return false;
    }
    Call(rtb, L"SetJustification")
        .i(L"InJustification", place == Place::corner ? kTextJustifyRight : kTextJustifyCenter)
        .run();
    double so[2] = {2, 2};
    Call(rtb, L"SetShadowOffset").raw(L"InShadowOffset", so, (int)sizeof so).run();
    float sc[4] = {0, 0, 0, 1};
    Call(rtb, L"SetShadowColorAndOpacity").raw(L"InShadowColorAndOpacity", sc, (int)sizeof sc).run();
    double rt[2] = {place == Place::corner ? -kCornerMarginX : 0.0, y};
    Call(rtb, L"SetRenderTranslation").raw(L"Translation", rt, (int)sizeof rt).run();
    if (!Call(rw, L"SetVisibility").i(L"InVisibility", kSlateVisHitTestInvisible).run())
    {
        why = "set_visibility_failed";
        return false;
    }
    if (!Call(rw, L"AddToViewport").i(L"ZOrder", kToastZOrder).run())
    {
        why = "add_to_viewport_failed";
        return false;
    }
    if (place == Place::top)
    {
        Call(rtb, L"SetAutoWrapText").b(L"InAutoTextWrap", true).run();
        double an[4] = {0, 0, 1, 1};
        Call(rw, L"SetAnchorsInViewport").raw(L"Anchors", an, (int)sizeof an).run();
        double al[2] = {0, 0};
        Call(rw, L"SetAlignmentInViewport").raw(L"Alignment", al, (int)sizeof al).run();
    }
    else if (place == Place::corner)
    {
        double an[4] = {1, 0, 1, 0};
        Call(rw, L"SetAnchorsInViewport").raw(L"Anchors", an, (int)sizeof an).run();
        double al[2] = {1, 0};
        Call(rw, L"SetAlignmentInViewport").raw(L"Alignment", al, (int)sizeof al).run();
    }
    m.w = rw;
    m.tb = rtb;
    m.world = world();
    m.txt = txt;
    return true;
}

bool same_world(const Msg &m)
{
    Ref cur = world();
    return m.world && cur && m.world.same(cur);
}

int w_create(const std::string &txt, double y = kToastDefaultY, Place place = Place::mid)
{
    Msg m;
    std::string why;
    if (!create(m, txt, why, y, place))
    {
        ui_log(why);
        return 0;
    }
    int h = ++g_nextH;
    widgets()[h] = m;
    return h;
}

bool w_set(int h, const std::string &txt)
{
    auto it = widgets().find(h);
    if (it == widgets().end())
        return false;
    if (!set_text(it->second.tb, txt))
    {
        ui_log("set_text_failed");
        return false;
    }
    it->second.txt = txt;
    return true;
}

void w_remove(int h)
{
    auto it = widgets().find(h);
    if (it == widgets().end())
        return;
    Msg m = it->second;
    widgets().erase(it);
    if (m.w && same_world(m))
        call0(m.w, L"RemoveFromParent");
}

bool w_alive(int h)
{
    auto it = widgets().find(h);
    return it != widgets().end() && it->second.w && it->second.tb && same_world(it->second);
}

struct Top
{
    int h = 0;
    std::string txt;
    double until = 0;
    bool corner = false;
};

std::unordered_map<std::string, Top> &tops()
{
    static std::unordered_map<std::string, Top> m;
    return m;
}

void top_drop(const std::string &id)
{
    auto it = tops().find(id);
    if (it == tops().end())
        return;
    int h = it->second.h;
    tops().erase(it);
    w_remove(h);
}

void top_show(const std::string &id, const std::string &txt, double secs, bool corner = false)
{
    double until = secs > 0 ? now() + secs : 0;
    auto it = tops().find(id);
    if (it != tops().end() && it->second.corner == corner && w_alive(it->second.h))
    {
        if (it->second.txt != txt && w_set(it->second.h, txt))
            it->second.txt = txt;
        it->second.until = until;
        return;
    }
    top_drop(id);
    int h = w_create(txt, corner ? kCornerTopY : kToastTopY, corner ? Place::corner : Place::top);
    if (!h)
        return;
    tops()[id] = Top{h, txt, until, corner};
    logf("ui.top_show id=%s kind=%s ttl_s=%d", lf_q(id).c_str(), corner ? "corner" : "viewport",
         secs > 0 ? (int)secs : 0);
}

void top_tick()
{
    std::vector<std::string> gone;
    double t = now();
    for (auto &[id, m] : tops())
        if (!w_alive(m.h) || (m.until > 0 && t >= m.until))
            gone.push_back(id);
    for (const auto &id : gone)
        top_drop(id);
}

bool queue_on();
constexpr int kTutH = 1 << 30;
tutl::Waiter g_wait;
std::string g_tutWhy;

bool tut_on()
{
    return fi("uitut", 1) == 1;
}

int b_create(const std::string &txt)
{
    if (!tut_on() || !queue_on())
        return w_create(txt);
    return tutl::create(
        g_wait, g_tutWhy, txt, now(), (double)fi("uitutwait", 2), kTutH,
        [](const std::string &t, std::string &why) { return tut::show(t, "NOLA", why); },
        [](const std::string &t) { return w_create(t); }, [](const std::string &s) { log("tut.wait msg=" + lf_q(s)); });
}

bool b_set(int h, const std::string &txt)
{
    return h == kTutH ? tut::set(txt) : w_set(h, txt);
}

void b_remove(int h)
{
    if (h == kTutH)
        tut::release();
    else
        w_remove(h);
}

bool b_alive(int h)
{
    return h == kTutH ? (tut_on() && tut::mine()) : w_alive(h);
}

uiq::Board &board()
{
    static uiq::Board b = [] {
        uiq::Board x(uiq::Backend{b_create, b_set, b_remove, b_alive});
        x.log = [](const std::string &s) { log("ui.board msg=" + lf_q(s)); };
        return x;
    }();
    return b;
}

bool queue_on()
{
    return fi("uiq", 1) == 1;
}
bool g_sessBlock = false;

void sync_life()
{
    board().max_life = fd("uimaxlife", 120);
}

bool session_id(std::string_view id)
{
    return id.substr(0, 12) == "s2m_session_";
}
int queue_max()
{
    return (int)fi("uiqmax", 4);
}

void show(const std::string &id, const std::string &txt, double secs)
{
    sync_life();
    board().show(id, txt, secs, now(), queue_on(), queue_max());
    double life = secs > 0 ? secs : board().max_life;
    if (life > 0)
        after(Mod::x0, life, [] { board().tick(now(), queue_on(), queue_max()); });
}

void clear(const std::string &id)
{
    board().clear(id, now(), queue_on(), queue_max());
}

void clear_prefix(std::string_view p)
{
    board().clear_prefix(p, now(), queue_on(), queue_max());
}

std::string ui_status()
{
    int shown = 0, waiting = 0;
    std::string t = board().compose(now(), queue_max(), &shown, &waiting);
    for (auto &c : t)
        if (c == '\n')
            c = '|';
    return tut::status() + " uitut=" + std::to_string(tut_on() ? 1 : 0) +
           " | ui uiq=" + std::to_string(queue_on() ? 1 : 0) + " active=" + std::to_string(board().lines()) +
           " shown=" + std::to_string(shown) + " waiting=" + std::to_string(waiting) +
           " widgets=" + std::to_string(widgets().size()) + " top=" + std::to_string(tops().size()) + " board=[" + t +
           "]";
}

std::string ui_cmd(const std::vector<std::string> &a)
{
    if (a.size() >= 4 && a[1] == "show")
    {
        std::string t;
        for (size_t k = 4; k < a.size(); ++k)
            t += (t.empty() ? "" : " ") + a[k];
        show(a[2], t, std::atof(a[3].c_str()));
    }
    else if (a.size() >= 3 && a[1] == "clear")
        clear(a[2]);
    return ui_status();
}

// Once per session, as soon as a player controller exists to host the widget: the mods changed since the last
// sync_modpack run, so co-op is on the unmodded tables.
void overlay_stale_toast()
{
    static bool done = false;
    if (done)
        return;
    if (!overlay_stale())
    {
        done = true;
        return;
    }
    if (!local_pc())
        return;
    done = true;
    ui_msg("overlay_stale", nola_text::tx(nola_text::T::overlay_stale), 20.0);
}

void ui_tick()
{
    overlay_stale_toast();
    tut::tick();
    top_tick();
    sync_life();
    board().tick(now(), queue_on(), queue_max());
    if (board().lines() == 0)
        g_wait.reset();
}

void ui_init()
{
    cmd(Mod::x0, "ui", &ui_cmd);
    every(Mod::x0, "uitut", Rate::t250, [] { ui_tick(); });
    on_flag(Mod::x0, "uitut",
            [](const std::string &, const Val &, const Val &) { board().tick(now(), queue_on(), queue_max()); });
    status(Mod::x0, [] { return ui_status(); });
    for (const char *k : {"uiq", "uiqmax"})
        on_flag(Mod::x0, k,
                [](const std::string &, const Val &, const Val &) { board().tick(now(), queue_on(), queue_max()); });
}
ModReg g_uiReg(Mod::x0, "ui", &ui_init);
} // namespace
} // namespace x0::in

namespace x0
{
void screen_text(std::string_view id, std::string_view text)
{
    std::string i(id), t(text);
    if (!on_game_thread())
    {
        post([i, t] { screen_text(i, t); });
        return;
    }
    try
    {
        in::show(i, t, 0);
    }
    catch (...)
    {
        in::ui_exc("screen_text", i);
    }
}

namespace
{
void text_keep_drop(TextKeep &k) noexcept
{
    if (k.n > 0)
    {
        (void)FText::StealFromBuffer(k.b);
        k.n = 0;
    }
}

void text_keep_copy(TextKeep &dst, const TextKeep &src)
{
    if (&dst == &src)
        return;
    text_keep_drop(dst);
    if (src.n <= 0)
        return;
    const void *textData = *reinterpret_cast<const void *const *>(src.b);
    if (FText::ValueOpsProperty && FText::StaticSize_Private > 0 && FText::StaticSize_Private <= (int)sizeof dst.b &&
        src.n == FText::StaticSize_Private && textData)
        FText::ValueOpsProperty->CopyCompleteValue(dst.b, src.b);
    else
        std::memcpy(dst.b, src.b, sizeof dst.b);
    dst.n = src.n;
}
} // namespace

TextKeep::~TextKeep()
{
    text_keep_drop(*this);
}

TextKeep::TextKeep(const TextKeep &o)
{
    text_keep_copy(*this, o);
}

TextKeep &TextKeep::operator=(const TextKeep &o)
{
    text_keep_copy(*this, o);
    return *this;
}

TextKeep::TextKeep(TextKeep &&o) noexcept
{
    std::memcpy(b, o.b, sizeof b);
    n = o.n;
    std::memset(o.b, 0, sizeof o.b);
    o.n = 0;
}

TextKeep &TextKeep::operator=(TextKeep &&o) noexcept
{
    if (this == &o)
        return *this;
    text_keep_drop(*this);
    std::memcpy(b, o.b, sizeof b);
    n = o.n;
    std::memset(o.b, 0, sizeof o.b);
    o.n = 0;
    return *this;
}

bool text_keep(const Ref &tb, TextKeep &out)
{
    int sz = FText::StaticSize();
    if (!tb || sz <= 0 || sz > (int)sizeof out.b)
        return false;
    Call c(tb, L"GetText");
    text_keep_drop(out);
    if (!c.run() || !c.rraw(out.b, sz))
        return false;
    out.n = sz;
    return true;
}

bool text_put(const Ref &tb, const TextKeep &k)
{
    if (!tb || k.n <= 0 || k.n != FText::StaticSize())
        return false;
    Call c(tb, L"SetText");
    c.raw(L"InText", k.b, k.n);
    return c.run();
}

bool text_set(const Ref &tb, std::string_view text)
{
    return in::set_text(tb, std::string(text));
}

void screen_text_clear(std::string_view id)
{
    std::string i(id);
    if (!on_game_thread())
    {
        post([i] { screen_text_clear(i); });
        return;
    }
    try
    {
        in::clear(i);
    }
    catch (...)
    {
        in::ui_exc("screen_text_clear", i);
    }
}

void ui_msg(std::string_view id, std::string_view text, double secs)
{
    if (fi("uimsg", 1) != 1)
        return;
    if (in::g_sessBlock && in::session_id(id))
        return;
    std::string i(id), t(text);
    if (!on_game_thread())
    {
        post([i, t, secs] { ui_msg(i, t, secs); });
        return;
    }
    try
    {
        in::show(i, t, secs);
    }
    catch (...)
    {
        in::ui_exc("ui_msg", i);
    }
}

void ui_top(std::string_view id, std::string_view text, double secs)
{
    if (fi("uimsg", 1) != 1)
        return;
    std::string i(id), t(text);
    if (!on_game_thread())
    {
        post([i, t, secs] { ui_top(i, t, secs); });
        return;
    }
    try
    {
        in::top_show(i, t, secs);
    }
    catch (...)
    {
        in::ui_exc("ui_top", i);
    }
}

void ui_corner(std::string_view id, std::string_view text, double secs)
{
    if (fi("uimsg", 1) != 1)
        return;
    std::string i(id), t(text);
    if (!on_game_thread())
    {
        post([i, t, secs] { ui_corner(i, t, secs); });
        return;
    }
    try
    {
        in::top_show(i, t, secs, true);
    }
    catch (...)
    {
        in::ui_exc("ui_corner", i);
    }
}

void ui_corner_clear(std::string_view id)
{
    ui_top_clear(id);
}

void ui_top_clear(std::string_view id)
{
    std::string i(id);
    if (!on_game_thread())
    {
        post([i] { ui_top_clear(i); });
        return;
    }
    try
    {
        in::top_drop(i);
    }
    catch (...)
    {
        in::ui_exc("ui_top_clear", i);
    }
}

void ui_session_end()
{
    in::g_sessBlock = true;
    if (!on_game_thread())
    {
        post([] { ui_session_end(); });
        return;
    }
    try
    {
        in::clear_prefix("s2m_session_");
        in::clear_prefix("s2m_save_");
        in::clear_prefix("rev");
        in::clear_prefix("lock_");
        in::clear_prefix("s2m_travel_");
    }
    catch (...)
    {
        in::ui_exc("session_end", "session");
    }
}

void ui_session_begin()
{
    in::g_sessBlock = false;
}

bool ui_session_blocked()
{
    return in::g_sessBlock;
}
} // namespace x0
