#pragma once
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>

namespace solo
{
enum Pol : long
{
    polStock = 0,
    polHost = 1,
    polClient = 2
};
constexpr uint32_t kAutoBit = 1u << 1;
constexpr uint32_t kClientMask = 0x400u | kAutoBit;
constexpr uint32_t kAutoType = 1;

inline uint32_t eff_mask(uint32_t st, long pol, bool joinPass)
{
    uint32_t m = pol == polHost ? (st & ~kAutoBit) : pol == polClient ? kClientMask : st;
    return joinPass ? (m | kAutoBit) : m;
}

struct PassCount
{
    int asked = 0, allowed = 0;
};

inline void count_pass(PassCount &c, bool pass, uint32_t type, bool result)
{
    if (!pass || type != kAutoType)
        return;
    ++c.asked;
    if (result)
        ++c.allowed;
}

// ---------------------------------------------------------------------------
// Host scene lifecycle.
//
// STALKER 2 chains back-to-back SetDialog nodes through the same UDialogView, so the
// edges that flag "the dialog appeared" for the first scene (a closed widget, a new
// view pointer) never fire for the next node in the chain: `shown` stays true and the
// view pointer is unchanged. Treating that as "still starting" leaves the state at
// `starting` until qscenewait expires, which broadcasts alive=0 and makes the client
// tear down live subtitles mid-conversation. A continuously shown scene is therefore
// promoted to open.
// ---------------------------------------------------------------------------
enum SceneSt : int
{
    scClosed = 0,
    scStarting = 1,
    scOpen = 2
};

struct SceneHostState
{
    int st = scClosed;
    double at = 0;            // scene handed off to the host
    double liveAt = 0;        // last tick the scene was visible (shown or cine)
    double openAt = 0;        // when st became scOpen
    double closeAt = 0;       // when the close debounce started
    double shownAt = 0;       // when `shown` became true continuously
    bool closed = false;      // widget was closed after this scene started
    bool prevOpen = false;    // previous scene was already open at handoff
    bool vid = false;         // kind == 'V' (PlayVideo / cutscene sequence)
    bool vidEverSeen = false; // the video widget/player was observed live at least once
    bool everOpen = false;    // a dialog view or the video widget itself was seen (cine alone is not enough)
    uint64_t view = 0;        // last dialog view pointer
};

struct SceneHostTick
{
    double now = 0;
    bool shown = false;
    uint64_t view = 0;
    bool cine = false;
    bool vidActive = false; // live Bink video widget/player observed this tick
};

struct SceneHostCfg
{
    double wait = 8.0;      // qscenewait: give up when nothing became visible
    double deb = 0.7;       // qscenedeb: close debounce once visible
    double cap = 600.0;     // qscenecap
    double blind = 90.0;    // qsceneblind: longest an open video whose player was never seen holds the scene (0 = cap)
    double grace = 1.0;     // continuous-shown handoff grace
    double minOpen = 0.0;   // videos hold this long before a close is accepted
    bool viewChange = true; // qsceneview
};

enum class SceneHostEv
{
    none,
    opened,
    closed,
    timeout
};

inline void scene_host_begin(SceneHostState &s, double now, bool vid, bool prevShown, bool prevOpen, uint64_t prevView)
{
    s.st = scStarting;
    s.at = now;
    s.liveAt = now; // the wait window is measured from the handoff
    s.openAt = 0;
    s.closeAt = 0;
    s.shownAt = prevShown ? now : 0;
    s.closed = !prevShown;
    s.prevOpen = prevOpen;
    s.vid = vid;
    s.vidEverSeen = false;
    s.everOpen = false;
    s.view = prevView;
}

inline SceneHostEv scene_host_step(SceneHostState &s, const SceneHostTick &t, const SceneHostCfg &c)
{
    if (s.st == scClosed)
        return SceneHostEv::none;
    const bool active = t.shown || t.cine || t.vidActive;
    if (t.vidActive)
    {
        s.vidEverSeen = true;
        if (!s.everOpen)
            s.everOpen = true;
    }
    if (t.shown)
    {
        if (!s.everOpen)
            s.everOpen = true;
        if (s.shownAt <= 0)
            s.shownAt = t.now;
    }
    else
        s.shownAt = 0;
    if (active)
        s.liveAt = t.now;
    if (s.st == scStarting && !t.shown)
        s.closed = true; // widget closed while starting: a later show is a fresh open
    if (s.st == scStarting)
    {
        bool open = false;
        if (t.shown)
        {
            if (s.closed || (c.viewChange && t.view != s.view))
                open = true; // a fresh UDialogView appeared
            else if (s.prevOpen)
                open = true; // chained handoff kept the live widget
            else if (t.now - s.shownAt >= c.grace)
                open = true; // shown never dropped: accept the reused widget
        }
        else if (s.vid && (t.cine || t.vidActive))
            open = true; // the video player replaced the dialog view
        if (open)
        {
            s.st = scOpen;
            s.openAt = t.now;
            s.closeAt = 0;
            s.view = t.view;
            return SceneHostEv::opened;
        }
        // A video whose player was never observed has no trustworthy close signal: the
        // cinematic lock can drop right after Bink takes over. Hold the scene until the
        // safety cap so a probe miss cannot tear the client out of the cutscene early.
        const double wait = (s.vid && !s.everOpen) ? c.cap : c.wait;
        if (!active && t.now - s.liveAt > wait)
        {
            s.st = scClosed;
            return SceneHostEv::timeout;
        }
        return SceneHostEv::none;
    }
    // scOpen
    if (t.now - s.at > c.cap)
    {
        s.st = scClosed;
        return SceneHostEv::closed;
    }
    if (active)
    {
        s.closeAt = 0;
        s.view = t.view;
        return SceneHostEv::none;
    }
    if (s.closeAt <= 0)
        s.closeAt = t.now;
    const bool deb = t.now - s.closeAt >= c.deb;
    bool held = t.now - s.at >= c.minOpen && t.now - s.openAt >= c.minOpen;
    // Bink PlayVideo releases the cinematic lock within a few hundred milliseconds of
    // starting, so `cine` alone is never proof that the video ended. Until the video
    // widget/player itself has been seen, keep the scene open and let the next handoff
    // close it. A player the probe never finds still gives out after `blind`, not the
    // safety cap: an open scene freezes and hides the clients on the host.
    if (s.vid && !s.everOpen && (c.blind <= 0 || t.now - s.openAt < c.blind))
        held = false;
    if (deb && held)
    {
        s.st = scClosed;
        s.closeAt = 0;
        return SceneHostEv::closed;
    }
    return SceneHostEv::none;
}

// ---------------------------------------------------------------------------
// Cutscene sub-quest nodes.
//
// A muted cutscene sub-quest (e.g. c_e06_mq02_..._cutscene) is host-only, but its
// internal start/sequence helpers implement the very dialogue the client scene copies.
// While the matching scene is active, helpers under that quest prefix must run on the
// client too; unrelated quest nodes stay muted.
// ---------------------------------------------------------------------------
inline bool is_cutscene_quest(std::wstring_view q)
{
    if (q.size() >= 2 && q[0] == L'c' && q[1] == L'_')
        return true;
    return q.find(L"cutscene") != std::wstring_view::npos;
}

inline bool is_scene_helper_token(std::wstring_view t)
{
    static constexpr std::wstring_view kTok[] = {L"start", L"seq",       L"sequence",  L"cutscene",
                                                 L"begin", L"setdialog", L"playvideo", L"trigger"};
    for (std::wstring_view k : kTok)
        if (t == k)
            return true;
    return false;
}

inline bool scene_helper_node(std::wstring_view sid, std::wstring_view quest, bool cutscene)
{
    if (!cutscene || quest.empty() || sid.size() <= quest.size() + 1)
        return false;
    if (sid.compare(0, quest.size(), quest) != 0 || sid[quest.size()] != L'_')
        return false;
    std::wstring_view rest = sid.substr(quest.size() + 1);
    while (!rest.empty())
    {
        const size_t u = rest.find(L'_');
        if (is_scene_helper_token(rest.substr(0, u)))
            return true;
        if (u == std::wstring_view::npos)
            break;
        rest.remove_prefix(u + 1);
    }
    return false;
}

// Client plan for a host scene handoff. A video keeps the scene take open across the
// asynchronous StartNode dispatch (the video's own StartQuestNode reaches sn_detour a
// tick after XStartQuestNodeBySID returns, so clearing the take there gets it muted),
// and its host-open mirror is driven by the host's alive flag instead.
struct SceneApplyPlan
{
    bool take = false;
    bool hostOpen = false;
};

inline SceneApplyPlan scene_apply_plan(bool vid, bool allowed, bool open)
{
    SceneApplyPlan p;
    p.take = allowed && vid;
    p.hostOpen = allowed && !vid && open;
    return p;
}

// Client side of a video scene: the host broadcasts alive=0 when it leaves or skips.
// Before the first alive=1 tick (short cutscene, join race) only the startup grace may
// end the take, so a stale pre-start broadcast cannot kill a video that just began.
inline bool scene_video_dead(bool aliveSeen, int alive, double now, double at, double armed)
{
    if (alive != 0)
        return false;
    if (aliveSeen)
        return true;
    return now - at >= armed;
}

// A pooled viewport widget can stay in the viewport with Visibility=Collapsed after playback
// ends; only a widget that is both in the viewport and visible counts as a playing video.
inline bool video_widget_on(bool inViewport, bool visible)
{
    return inViewport && visible;
}

// NPC spawner arming signals. Under natnpc the host owns NPC spawning and replicates the
// copies; letting a client also arm its own spawner duplicates every wave locally for
// pop.alife to chase and hide. Despawn receivers and non-spawner story signals keep
// flowing on clients.
inline bool is_npc_spawner_signal(std::string_view sid)
{
    if (sid.find("EnableSpawn") == std::string_view::npos)
        return false;
    return sid.find("Despawn") == std::string_view::npos;
}

// PlayVideo nodes belong to the scene follow (qscenevid) once it owns the scene; replaying
// the relayed/catch-up copy as well starts the same video twice.
inline bool is_playvideo_node(std::string_view sid)
{
    return sid.find("PlayVideo") != std::string_view::npos || sid.find("playvideo") != std::string_view::npos;
}

// Base service topics: a `_<name>topic` line, optionally with a trailing `_<digits>` index.
inline bool is_base_service_topic(std::wstring_view low)
{
    // Strip optional trailing _<digits> suffix (e.g. _hellotopic_1).
    size_t end = low.size();
    const size_t us = low.rfind(L'_');
    if (us != std::wstring_view::npos && us + 1 < end)
    {
        bool digits = true;
        for (size_t i = us + 1; i < end; ++i)
            if (low[i] < L'0' || low[i] > L'9')
            {
                digits = false;
                break;
            }
        if (digits)
            end = us;
    }
    constexpr std::wstring_view kKeep[] = {L"_hellotopic", L"_tradetopic", L"_upgradetopic",
                                           L"_healtopic",  L"_byetopic",   L"_busytopic"};
    for (std::wstring_view suf : kKeep)
        if (end >= suf.size() && low.substr(end - suf.size(), suf.size()) == suf)
            return true;
    return false;
}

inline bool is_ascii_upper_w(wchar_t c)
{
    return c >= L'A' && c <= L'Z';
}

inline bool is_ascii_lower_w(wchar_t c)
{
    return c >= L'a' && c <= L'z';
}

// A token begins at a lower-to-Upper edge, or at the last capital of an acronym before a lowercase run
// (RMSPlayer -> RMS | Player).
inline bool is_camel_break(std::wstring_view s, size_t j)
{
    const wchar_t prev = s[j - 1], cur = s[j];
    if (is_ascii_upper_w(cur) && is_ascii_lower_w(prev))
        return true;
    return is_ascii_upper_w(cur) && is_ascii_upper_w(prev) && j + 1 < s.size() && is_ascii_lower_w(s[j + 1]);
}

// Vendor names as they appear at the start of a sid token: "hananasvili" matches "hana", but a name
// buried inside a longer word ("beforestar") does not.
inline bool is_vendor_token(std::wstring_view tok)
{
    constexpr std::wstring_view kVendors[] = {
        L"hoteev",    L"eremeev",    L"sidorovich", L"boroda",   L"guron",     L"garpia",   L"konder",  L"hors",
        L"kardan",    L"batalov",    L"tihij",      L"bereza",   L"junker",    L"suska",    L"ponuryj", L"gera",
        L"ganza",     L"gavaec",     L"poplavok",   L"pifagor",  L"spica",     L"nikolaic", L"foma",    L"kostoprav",
        L"alenskij",  L"komissarov", L"lisajnik",   L"hana",     L"levafan",   L"doroznuk", L"orest",   L"hmaruk",
        L"stepsel",   L"ivajlov",    L"banzaj",     L"medulin",  L"kovyraska", L"multik",   L"semenyc", L"burahovskij",
        L"antonovic", L"trader",     L"technician", L"bartender"};
    for (std::wstring_view v : kVendors)
        if (tok.starts_with(v))
            return true;
    return false;
}

// Dialog sid as the game spells it (case intact). Base service topics and vendor-named setdialog lines match.
inline bool is_vendor_dialog_sid(std::wstring_view sid)
{
    std::wstring low(sid.size(), L'\0');
    for (size_t i = 0; i < sid.size(); ++i)
        low[i] = static_cast<wchar_t>(std::towlower(sid[i]));
    if (is_base_service_topic(low))
        return true;
    if (low.find(L"setdialog") == std::wstring::npos)
        return false;
    const std::wstring_view lv(low);
    const size_t n = sid.size();
    size_t i = 0;
    while (i < n)
    {
        if (!is_ascii_upper_w(sid[i]) && !is_ascii_lower_w(sid[i]))
        {
            ++i;
            continue;
        }
        size_t j = i + 1;
        while (j < n && (is_ascii_upper_w(sid[j]) || is_ascii_lower_w(sid[j])) && !is_camel_break(sid, j))
            ++j;
        if (is_vendor_token(lv.substr(i, j - i)))
            return true;
        i = j;
    }
    return false;
}

inline bool scene_should_stamp_end(bool vid, std::string_view why)
{
    return !vid && !why.empty() && why != "start_failed";
}

struct SceneTeardownPlan
{
    bool run = false;
    bool tryCloseFirst = false;
    bool clearQueue = false;
};

inline SceneTeardownPlan scene_teardown_plan(bool vid, bool dlgActive, bool superseded, std::string_view why,
                                             bool inVendor, bool cineOn, bool sceneActive, bool qsceneClose)
{
    SceneTeardownPlan p;
    if (!qsceneClose || vid || (!dlgActive && !superseded) || why == "start_failed" || inVendor || cineOn ||
        sceneActive)
    {
        return p;
    }
    p.run = true;
    p.tryCloseFirst = dlgActive;
    p.clearQueue = false;
    return p;
}

inline bool scene_fallback_clear_queue(bool superseded, bool closeOk, bool dlgAfter)
{
    return superseded || !closeOk || dlgAfter;
}
} // namespace solo
