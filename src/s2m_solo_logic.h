#pragma once
#include <cstdint>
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
    double at = 0;         // scene handed off to the host
    double liveAt = 0;     // last tick the scene was visible (shown or cine)
    double openAt = 0;     // when st became scOpen
    double closeAt = 0;    // when the close debounce started
    double shownAt = 0;    // when `shown` became true continuously
    bool closed = false;   // widget was closed after this scene started
    bool prevOpen = false; // previous scene was already open at handoff
    bool vid = false;      // kind == 'V' (PlayVideo / cutscene sequence)
    uint64_t view = 0;     // last dialog view pointer
};

struct SceneHostTick
{
    double now = 0;
    bool shown = false;
    uint64_t view = 0;
    bool cine = false;
};

struct SceneHostCfg
{
    double wait = 8.0;      // qscenewait: give up when nothing became visible
    double deb = 0.7;       // qscenedeb: close debounce once visible
    double cap = 600.0;     // qscenecap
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
    s.view = prevView;
}

inline SceneHostEv scene_host_step(SceneHostState &s, const SceneHostTick &t, const SceneHostCfg &c)
{
    if (s.st == scClosed)
        return SceneHostEv::none;
    if (t.shown || t.cine)
        s.liveAt = t.now;
    if (t.shown)
    {
        if (s.shownAt <= 0)
            s.shownAt = t.now;
    }
    else
        s.shownAt = 0;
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
        else if (t.cine && s.vid)
            open = true; // the video player replaced the dialog view
        if (open)
        {
            s.st = scOpen;
            s.openAt = t.now;
            s.closeAt = 0;
            s.view = t.view;
            return SceneHostEv::opened;
        }
        if (!t.shown && !t.cine && t.now - s.liveAt > c.wait)
        {
            s.st = scClosed;
            return SceneHostEv::timeout;
        }
        return SceneHostEv::none;
    }
    // scOpen
    if (t.shown || t.cine)
    {
        s.closeAt = 0;
        s.view = t.view;
        if (t.now - s.at > c.cap)
        {
            s.st = scClosed;
            return SceneHostEv::closed;
        }
        return SceneHostEv::none;
    }
    if (s.closeAt <= 0)
        s.closeAt = t.now;
    const bool deb = t.now - s.closeAt >= c.deb;
    const bool held = t.now - s.at >= c.minOpen && t.now - s.openAt >= c.minOpen;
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
} // namespace solo
