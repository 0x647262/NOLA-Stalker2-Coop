#include "s2m_travel.h"
#include "s2m_hubs.h"
#include "s2m_mq_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>

// Defined in s2m_solo.cpp: the client keeps its video scene take open while the host still
// reports the Bink video as alive. Travel must not release the remote cinematic before that.
extern "C" bool s2m_solo_scene_video_hold();

namespace s2t
{

namespace
{

std::string fmt(const char *f, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    int n = std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    if (n < 0)
        return std::string();
    if (static_cast<size_t>(n) < sizeof buf)
        return std::string(buf, static_cast<size_t>(n));
    std::string big(static_cast<size_t>(n) + 1, '\0');
    va_start(ap, f);
    std::vsnprintf(&big[0], big.size(), f, ap);
    va_end(ap);
    big.resize(static_cast<size_t>(n));
    return big;
}

const char *tf(bool b)
{
    return b ? "true" : "false";
}

std::string lfQuote(const std::string &s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return s;
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back((char)c);
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back((char)c);
    }
    o.push_back('"');
    return o;
}

double rad(double deg)
{
    return deg * 3.14159265358979323846 / 180.0;
}

double dist3(const Vec3 &a, double bx, double by, double bz)
{
    return std::sqrt((a.x - bx) * (a.x - bx) + (a.y - by) * (a.y - by) + (a.z - bz) * (a.z - bz));
}

double dist2(double ax, double ay, double bx, double by)
{
    return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}
bool isAlpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

size_t spanWhile(const std::string &s, size_t i, bool (*pred)(char))
{
    while (i < s.size() && pred(s[i]))
        ++i;
    return i;
}

bool numChar(char c)
{
    return isDigit(c) || c == '.';
}
bool wordChar(char c)
{
    return isDigit(c) || isAlpha(c) || c == '_';
}

std::vector<std::string> splitTabs(const std::string &line)
{
    std::vector<std::string> out;
    size_t a = 0;
    for (;;)
    {
        size_t b = line.find('\t', a);
        if (b == std::string::npos)
        {
            out.push_back(line.substr(a));
            break;
        }
        out.push_back(line.substr(a, b - a));
        a = b + 1;
    }
    return out;
}

std::string unescape(const std::string &v)
{
    std::string o;
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (v[i] == '\\' && i + 1 < v.size())
        {
            char c = v[i + 1];
            if (c == '\\')
            {
                o += '\\';
                ++i;
            }
            else if (c == 't')
            {
                o += '\t';
                ++i;
            }
            else if (c == 'r')
            {
                o += '\r';
                ++i;
            }
            else if (c == 'n')
            {
                o += '\n';
                ++i;
            }
            else
                o += v[i];
        }
        else
        {
            o += v[i];
        }
    }
    return o;
}

} // namespace

std::string luaNum(double v)
{
    if (std::isnan(v))
        return "nan";
    if (std::isinf(v))
        return v > 0 ? "inf" : "-inf";
    return fmt("%.14g", v);
}

std::string luaFloat(double v)
{
    std::string s = luaNum(v);
    if (s.find_first_of(".en") == std::string::npos)
        s += ".0";
    return s;
}

bool parseCineTsv(const std::string &text, CineTable &out, std::string &err)
{
    out.scene.clear();
    out.lead.clear();
    size_t pos = 0;
    int lineNo = 0;
    bool header = true;
    std::map<std::string, int> seen;
    while (pos < text.size())
    {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() : nl + 1;
        ++lineNo;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (header)
        {
            header = false;
            continue;
        }
        if (line.empty())
            continue;
        std::vector<std::string> c = splitTabs(line);
        if (c.size() < 5)
        {
            err = fmt("line_%d_cols", lineNo);
            return false;
        }
        const std::string &tbl = c[0];
        if (c[1].size() < 2 || c[1][0] != 's' || c[2].size() < 2 || c[2][0] != 'i')
        {
            err = fmt("line_%d_key", lineNo);
            return false;
        }
        std::string id = c[1].substr(1);
        int idx = std::atoi(c[2].c_str() + 1);
        const std::string &ty = c[3];
        std::string v = unescape(c[4]);
        std::string key = tbl + "/" + id + "/" + std::to_string(idx);
        if (seen[key]++)
        {
            err = fmt("line_%d_dup_key", lineNo);
            return false;
        }
        if (tbl == "sscene")
        {
            SceneRow &r = out.scene[id];
            if (idx == 1 && ty == "s")
                r.kind = v;
            else if (idx == 2 && ty == "b")
                r.tpFirst = (v == "true");
            else if (idx == 3 && ty == "b")
                r.s2c = (v == "true");
            else
            {
                err = fmt("line_%d_scene_col", lineNo);
                return false;
            }
        }
        else if (tbl == "slead")
        {
            LeadRow &r = out.lead[id];
            if (idx == 1 && ty == "s")
                r.scene = v;
            else if (idx == 2 && ty == "i")
                r.steps = std::atoi(v.c_str());
            else if (idx == 3 && ty == "b")
                r.tpOnPath = (v == "true");
            else
            {
                err = fmt("line_%d_lead_col", lineNo);
                return false;
            }
        }
        else
        {
            err = fmt("line_%d_table_%s", lineNo, tbl.c_str());
            return false;
        }
    }
    return true;
}

double Travel::fl(const char *name, double def)
{
    double v = 0;
    if (env_->flag(name, v))
        return v;
    return def;
}

bool Travel::loadCine(const std::string &tsvText)
{
    std::string err;
    CineTable t;
    if (!parseCineTsv(tsvText, t, err))
    {
        log("travel.cine_load ok=0 err=" + lfQuote(err) + " file=s2u_cine.tsv");
        cjLoaded_ = false;
        return false;
    }
    cj_ = std::move(t);
    cjLoaded_ = true;
    return true;
}

bool Travel::isMain(const std::string &sid)
{
    return s2m::mq::is_main_sid(sid);
}

void Travel::mqSeen(const std::string &sid)
{
    if (isMain(sid))
    {
        mq_.has = true;
        mq_.at = env_->now();
        mq_.sid = sid;
    }
}

bool Travel::mqSid(const std::string &sid)
{
    return fl("mqpull", 0) != 1 || isMain(sid);
}

bool Travel::mqOk()
{
    return fl("mqpull", 0) != 1 || cv_.mEp;
}

// A quest conversation the host announced (any quest, not only the main story) pulls the joiner beside the host.
bool Travel::dlgOk()
{
    return fl("dlgpull", 1) == 1 && cv_.qEp;
}

int Travel::mqFlag()
{
    if (!cv_.on)
    {
        cv_.hasMq0 = false;
        cv_.mqOn = false;
        return 0;
    }
    double now = env_->now();
    if (!cv_.hasMq0)
    {
        cv_.hasMq0 = true;
        cv_.mq0 = now;
    }
    if (!cv_.mqOn && (cv_.sleep || (mq_.has && mq_.at >= cv_.mq0 - fl("mqwin", 15))))
    {
        cv_.mqOn = true;
        if (cv_.sleep)
            log(fmt("travel.mq kind=%s why=sleeping", cv_.kind == "d" ? "dialog" : "cinematic"));
        else
            log(fmt("travel.mq kind=%s why=recent_sid sid=%s age_s=%.1f", cv_.kind == "d" ? "dialog" : "cinematic",
                    lfQuote(mq_.sid).c_str(), now - mq_.at));
    }
    return cv_.mqOn ? 1 : 0;
}

std::string Travel::lrFmt(double m)
{
    if (m >= 1e9)
        return "paused";
    return fmt("%g", m);
}

double Travel::lrEff(double now)
{
    bool hard = false, soft = false, havePull = false;
    double pull = 0;
    for (auto &kv : lr_.req)
    {
        const LeashReq &q = kv.second;
        if (!q.hasUntil || now < q.untilT)
        {
            if (q.m >= 1e9)
            {
                if (q.hard)
                    hard = true;
                else
                    soft = true;
            }
            else if (!havePull || q.m < pull)
            {
                havePull = true;
                pull = q.m;
            }
        }
    }
    double base = lr_.base;
    if (hard)
        return 1e9;
    if (havePull)
        return std::min(pull, base);
    if (soft)
        return 1e9;
    return base;
}

void Travel::lrOn()
{
    if (lr_.on)
        return;
    lr_.on = true;
    lr_.req.clear();
    lr_.refused.clear();
    lr_.hasPull = false;
    lr_.hasLast = false;
    double v = 0;
    bool have = env_->flag("leashm", v);
    lr_.base = (have && v < 1e9) ? v : 350;
    lr_.flagSeen = have ? v : 350;
    lr_.hasFlagSeen = true;
    log("travel.leash_init own=1 base_m=" + lrFmt(lr_.base));
}

void Travel::lrSet(const std::string &name, double m, double secs, const std::string &why, bool hard)
{
    lrOn();
    double now = env_->now();
    bool hasSecs = secs >= 0;
    auto it = lr_.req.find(name);
    if (it != lr_.req.end() && !hasSecs && !it->second.hasUntil && it->second.m == m)
    {
        it->second.why = why;
        return;
    }
    LeashReq q;
    q.m = m;
    q.hasUntil = hasSecs;
    q.untilT = hasSecs ? now + secs : 0;
    q.hard = hard;
    q.why = why;
    lr_.req[name] = q;
    std::string s = fmt("travel.leash_set name=%s req_m=%s", lfQuote(name).c_str(), lrFmt(m).c_str());
    if (hasSecs)
        s += fmt(" dur_s=%g", secs);
    if (!why.empty())
        s += " why=" + lfQuote(why);
    s += " eff_m=" + lrFmt(lrEff(now));
    log(s);
}

void Travel::lrDrop(const std::string &name, const std::string &why)
{
    auto it = lr_.req.find(name);
    if (it == lr_.req.end())
        return;
    lr_.req.erase(it);
    log("travel.leash_drop name=" + lfQuote(name) + " why=" + lfQuote(why) + " eff_m=" + lrFmt(lrEff(env_->now())));
}

bool Travel::lrPull(const std::string &name, double m, double secs, const std::string &why)
{
    lrOn();
    double now = env_->now();
    std::string by, detail;
    for (auto &kv : lr_.req)
    {
        const LeashReq &q = kv.second;
        if (q.hard && q.m >= 1e9 && (!q.hasUntil || now < q.untilT))
        {
            by = kv.first;
            detail = "why=paused_by holder=" + lfQuote(kv.first);
        }
    }
    if (by.empty() && lr_.hasPull && lr_.pullName != name && now < lr_.pullUntil)
    {
        by = lr_.pullName;
        detail = fmt("why=active_pull holder=%s rem_s=%.0f", lfQuote(lr_.pullName).c_str(), lr_.pullUntil - now);
    }
    if (!by.empty())
    {
        auto &ref = lr_.refused[name];
        if (ref != by)
        {
            ref = by;
            log("travel.leash_pull ok=0 " + detail + " name=" + lfQuote(name) + " req_m=" + lrFmt(m));
        }
        return false;
    }
    lr_.refused.erase(name);
    lr_.hasPull = true;
    lr_.pullName = name;
    lr_.pullUntil = now + std::max(fl("leashpullwin", 20), secs >= 0 ? secs : 0);
    lrSet(name, m, secs, why, false);
    return true;
}

void Travel::lrApply()
{
    lrOn();
    double now = env_->now();
    double f = 0;
    if (env_->flag("leashm", f) && lr_.hasFlagSeen && f != lr_.flagSeen)
    {
        log("travel.leash_flag from_m=" + luaNum(lr_.base) + " to_m=" + luaNum(f));
        lr_.base = f;
        lr_.flagSeen = f;
    }
    std::string gone;
    for (auto it = lr_.req.begin(); it != lr_.req.end();)
    {
        if (it->second.hasUntil && now >= it->second.untilT)
        {
            gone += (gone.empty() ? "" : ",") + it->first;
            it = lr_.req.erase(it);
        }
        else
        {
            ++it;
        }
    }
    if (lr_.hasPull && now >= lr_.pullUntil)
        lr_.hasPull = false;
    double e = lrEff(now);
    if (!gone.empty())
        log("travel.leash_expire names=" + lfQuote(gone) + " eff_m=" + lrFmt(e));
    lr_.last = e;
    lr_.hasLast = true;
}

double Travel::leashM()
{
    if (lr_.hasLast)
        return lr_.last;
    return fl("leashm", 350);
}

void Travel::leashCheck(const Remote &r, const Vec3 &p)
{
    double leash = leashM();
    double d = dist2(r.x, r.y, p.x, p.y) / 100;
    const char *st = d > leash ? "out" : (d > leash - 50 ? "warn" : "ok");
    if (leashState_ != st)
    {
        leashState_ = st;
        log(fmt("travel.leash state=%s dist_m=%.0f", st, d));
    }
    if (std::strcmp(st, "out") == 0 && role_client())
    {
        if (!tpfLeash(r.x + 300, r.y, r.z))
            env_->legacySafeTeleport(r.x + 300, r.y, r.z);
    }
}

bool Travel::remoteCine()
{
    if (cv_.rk == "d")
        return false;
    return fl("cine", 0) == 1 && (cv_.rc || env_->now() < cv_.hideUntil);
}

bool Travel::localCine()
{
    return fl("cine", 0) == 1 && (env_->pcCinematicLocked() || (cv_.on && cv_.kind == "c"));
}

bool Travel::remoteCineCamera()
{
    if (fl("cine", 0) != 1 || !cine_kind_camera(cv_.rk))
        return false;
    // The last parsed kind survives the one-second tag gap, so a conversation that just ended never
    // re-hides the body for the hideUntil window.
    return cv_.rc || env_->now() < cv_.hideUntil;
}

bool Travel::localCineCamera()
{
    if (fl("cine", 0) != 1)
        return false;
    // The host is the talking player in its own conversation: the other players are not in the scene,
    // so their bodies are hidden (and their hit proxies parked) until it ends.
    if (env_->isHost() && cv_.on && cv_.kind == "d" && fl("cinehide", 1) == 1)
        return true;
    // A visible dialogue marks an in-world conversation even when the player controller reports a
    // cinematic camera lock; the talking peer's body stays on screen and posed through it. On a
    // client the host's tag is the only kind available, and a host conversation can lock the local
    // camera without taking the peer's body off screen.
    if (!cine_kind_camera(cv_.on ? cv_.kind : cv_.rk))
        return false;
    return env_->pcCinematicLocked() || (cv_.on && cv_.kind == "c");
}

bool Travel::remoteCineCameraView(int view)
{
    if (fl("cine", 0) != 1)
        return false;
    if (env_->isHost())
        return localCineCamera();
    // The host's own body follows the camera-only rule; every other client is a non-talking player and
    // stays hidden for as long as the host's scene lasts, whatever its kind.
    if (env_->viewPid(view) == 0)
        return remoteCineCamera();
    return fl("cinehide", 1) == 1 && (cv_.rc || env_->now() < cv_.hideUntil);
}

std::string Travel::outV()
{
    if (fl("cine", 0) != 1 || !(env_->isHost() || fl("cinetest", 0) == 1))
        return "";
    int mf = mqFlag();
    // Fourth field: 1 = main-story scene, 2 = other quest conversation. Older peers read only `1`.
    const int tag = mf == 1 ? 1 : (cv_.on && cv_.qd ? 2 : 0);
    return fmt("#V:%d,%d,%s,%d", cv_.on ? 1 : 0, cv_.tseq, cv_.kind.empty() ? "c" : cv_.kind.c_str(), tag);
}

void Travel::cineTick0()
{
    double now = env_->now();
    if (fl("cine", 0) != 1)
    {
        cv_.on = false;
        cv_.rc = false;
        return;
    }
    bool host = env_->isHost();
    bool test = fl("cinetest", 0) == 1;
    if (host || test)
    {
        bool cam = env_->pcCinematicLocked();
        if (fl("cinesleep", 0) == 1)
        {
            bool slp = env_->pawnSleeping();
            if (slp != cv_.sleep)
            {
                cv_.sleep = slp;
                log(fmt("travel.cine_sleep sleeping=%d", slp ? 1 : 0));
            }
            cam = cam || slp;
        }
        SceneSig sig;
        sig.camera = cam;
        if (fl("cinedlg", 0) == 1)
        {
            if (!cam && (fl("lead", 0) != 1 || env_->leadLockMine()))
            {
                if (!env_->dialogValid() || now - cv_.dwAt > 2)
                {
                    cv_.dwAt = now;
                    env_->dialogRescan();
                }
                if (env_->dialogValid())
                    sig.dialog = env_->dialogVisible();
            }
            sig.dialog = sig.dialog || env_->questDialogActive();
            sig.scene = env_->hostSceneOpen();
        }
        const SceneState st = scene_step(hold_, sig, now, fl("cinedlgoff", 1.0));
        cv_.signal = st.signal;
        if (st.on && !cv_.sceneOn)
            cv_.onAt = now;
        cv_.sceneOn = st.on;
        // A dialogue scene with no camera lock counts as a conversation (pulls and hides the other players) only
        // once the host is face to face with an NPC. Radio, PDA and ambient comment lines open the same scene while
        // the host walks around free, and must do neither. The partner stays latched for the rest of the scene.
        // The partner belongs to one stretch of raw evidence: it is forgotten when that stretch ends, not when the
        // debounce hold ends, so a comment line that starts inside the hold has to prove a partner of its own. The
        // hold itself still carries a conversation that is already on through its tail.
        const bool raw = cam || sig.dialog || sig.scene;
        if (cv_.rawOn && !raw)
        {
            cv_.talk = false;
            cv_.noPartnerLogged = false;
        }
        cv_.rawOn = raw;
        const char *partner = env_->talkPartner();
        bool on = st.on;
        if (!st.on)
        {
            cv_.talk = false;
            cv_.noPartnerLogged = false;
        }
        else if (!cam && !(cv_.on && cv_.kind == "c") && fl("talkgate", 1) == 1)
        {
            if (!cv_.talk && partner)
            {
                cv_.talk = true;
                log(fmt("travel.cine_host talk=1 kind=dialog why=%s", partner));
            }
            if (!cv_.talk && (raw || !cv_.on))
            {
                on = false;
                if (!cv_.noPartnerLogged)
                {
                    cv_.noPartnerLogged = true;
                    log("travel.cine_host on=0 kind=dialog why=no_partner");
                }
            }
        }
        // The kind is latched for the whole scene: a camera lock that drops mid-scene keeps the scene a
        // cutscene, and the kind of the scene that just ended stays on the wire so the peer never
        // mistakes the end of a conversation for the end of a cutscene.
        if (!cv_.on || cam)
            cv_.kind = cam ? "c" : (on ? "d" : cv_.kind);
        if (on != cv_.on)
        {
            cv_.on = on;
            log(fmt("travel.cine_host on=%d kind=%s", on ? 1 : 0, cv_.kind == "d" ? "dialog" : "cinematic"));
        }
        if (!cv_.on)
        {
            cv_.qd = false;
            cv_.qdAt = -1e9;
        }
        else if (cv_.kind == "d" && !cv_.qd && fl("dlgpull", 1) == 1 && now - cv_.qdAt >= 0.25)
        {
            // The conversation is a quest one when its partner is a known quest speaker, or, for any other
            // partner, when the quest system did something during the scene (a quest-graph answer shown, a quest
            // event or journal change). Either can resolve a few ticks after the scene edge, so ask until one does.
            // The signal may land just before the scene edge, hence the small lead. The scene is only on here once
            // the host has a partner, so a radio or comment line never reaches either test.
            cv_.qdAt = now;
            const char *why = env_->questSpeakerTalk()                  ? "speaker"
                              : env_->questSignalAt() >= cv_.onAt - 0.5 ? "signal"
                                                                        : nullptr;
            if (why)
            {
                cv_.qd = true;
                log(fmt("travel.cine_host quest=1 kind=dialog why=%s", why));
            }
        }
        Vec3 q;
        if (env_->pawnValid() && env_->pawnPos(q))
        {
            if (cv_.hasPos && now - cv_.posT < 1)
            {
                double d = dist3(q, cv_.pos.x, cv_.pos.y, cv_.pos.z);
                if (d > fl("cinejump", 3000))
                {
                    cv_.tseq += 1;
                    log(fmt("travel.cine_jump dist_cm=%.0f seq=%d", d, cv_.tseq));
                }
            }
            cv_.pos = q;
            cv_.posT = now;
            cv_.hasPos = true;
        }
    }
    if (host && !test)
        return;

    std::string v;
    bool have = env_->x1part("V", v);
    bool parsed = false;
    bool cOn = false;
    long ts = 0;
    std::string rk, rm;
    if (have)
    {
        size_t i = 0;
        if (i < v.size() && isDigit(v[i]))
        {
            char c = v[i];
            ++i;
            if (i < v.size() && v[i] == ',')
            {
                ++i;
                size_t j = spanWhile(v, i, isDigit);
                if (j > i)
                {
                    ts = std::strtol(v.substr(i, j - i).c_str(), nullptr, 10);
                    i = j;
                    if (i < v.size() && v[i] == ',')
                        ++i;
                    if (i < v.size() && isAlpha(v[i]))
                    {
                        rk = std::string(1, v[i]);
                        ++i;
                    }
                    if (i < v.size() && v[i] == ',')
                        ++i;
                    if (i < v.size() && isDigit(v[i]))
                        rm = std::string(1, v[i]);
                    parsed = true;
                    cOn = (c == '1');
                    cv_.rk = rk.empty() ? "c" : rk;
                    cv_.rm = (rm == "1");
                    cv_.rq = (rm == "2");
                    if (cOn && cv_.rm)
                        cv_.mEp = true;
                    if (cOn && cv_.rq)
                        cv_.qEp = true;
                }
            }
        }
    }
    if (!parsed)
    {
        if (cv_.rc)
        {
            cv_.rc = false;
            cv_.hideUntil = now + 1;
            cv_.offAt = now;
        }
        return;
    }
    if (cOn != cv_.rc)
    {
        cv_.rc = cOn;
        if (cOn)
        {
            cv_.mEp = cv_.rm;
            cv_.qEp = cv_.rq;
            cv_.placeEnd = false;
            cv_.cjWant = (cv_.rk == "d");
            // The same conversation can raise the edge again after a short gap; only the first edge
            // of a scene brings the follower to the host.
            const double rearm = fl("cjrearm", 4);
            if (cv_.cjWant && !scene_rearmed(now, cv_.offAt, rearm))
            {
                cv_.cjWant = false;
                log(fmt("travel.cjoin ok=0 why=same_scene gap_s=%.1f", now - cv_.offAt));
            }
        }
        if (cOn && cv_.rk == "d")
        {
            log(fmt("travel.cine_remote on=1 kind=dialog mq_ok=%d quest=%d", mqOk() ? 1 : 0, cv_.qEp ? 1 : 0));
        }
        else if (cOn)
        {
            log(fmt("travel.cine_remote on=1 kind=cinematic mq_ok=%d", mqOk() ? 1 : 0));
        }
        else
        {
            cv_.hideUntil = now + 1;
            cv_.offAt = now;
            cv_.cjWant = false;
            cv_.qEp = false;
            bool ok = mqOk();
            cv_.hasFollow = ok;
            cv_.followUntil = ok ? now + 3 : 0;
            // A conversation hid this player; once it is over, the player is put beside the host.
            cv_.placeEnd = ok && cv_.rk == "d" && fl("cinehide", 1) == 1;
            log(fmt("travel.cine_remote on=0 mq_ok=%d", ok ? 1 : 0));
        }
    }
    // The host's tag clears a few hundred milliseconds into a Bink video, but the host is
    // still inside the cutscene. While the client holds that video scene (scene take open,
    // host alive) keep the remote-cinematic window armed even after a local skip.
    if (!cOn && s2m_solo_scene_video_hold())
        cv_.hideUntil = std::max(cv_.hideUntil, now + 1.0);
    // A quest conversation announced after the edge (the host classifies its partner a few ticks in) still pulls
    // while the scene lasts: cjWant stays armed until it is spent or the scene ends.
    if (cv_.cjWant && (mqOk() || dlgOk()))
    {
        cv_.cjWant = false;
        Remote r;
        bool hr = env_->remoteIn("cjoin", r);
        Vec3 q;
        if (fl("cjoin", 0) == 1 && hr && env_->pawnValid() && now - r.recv < 1 && env_->pawnPos(q))
        {
            double d = dist3(q, r.x, r.y, r.z);
            if (d > fl("cjoinm", 1500))
            {
                bool ok;
                if (fl("tpfloor", 0) == 1)
                    ok = tpfNow(r.x, r.y, r.z, r.hasYaw ? std::optional<double>(r.yaw) : std::nullopt, "cjoin_dialog");
                else
                    ok = env_->pawnSetLocation(r.x + fl("cjoff", 150), r.y, r.z + 50);
                log(fmt("travel.cjoin ok=%d act=dialog why=%s dist_cm=%.0f", ok ? 1 : 0,
                        cv_.mEp ? "main" : (cv_.qEp ? "quest" : "any"), d));
            }
        }
    }
    if (cv_.hasRts && ts != cv_.rts)
    {
        cv_.hasFollow = true;
        cv_.followUntil = now + 3;
        log(fmt("travel.cine_tp seq=%ld", ts));
    }
    cv_.rts = ts;
    cv_.hasRts = true;
    if (cv_.hasFollow && !cOn && !cv_.fz)
    {
        if (now > cv_.followUntil)
        {
            cv_.hasFollow = false;
            cv_.placeEnd = false;
        }
        else
        {
            Remote r;
            bool hr = env_->remoteIn("cine_follow", r);
            Vec3 q;
            if (hr && env_->pawnValid() && now - r.recv < 1 && env_->pawnPos(q))
            {
                if (cv_.placeEnd)
                {
                    cv_.placeEnd = false;
                    const double d3 = dist3(q, r.x, r.y, r.z);
                    if (d3 > fl("cjoinm", 1500))
                    {
                        const bool ok = cjBeside(r.x, r.y, r.z, "scene_end");
                        log(fmt("travel.cjoin ok=%d act=scene_end dist_cm=%.0f", ok ? 1 : 0, d3));
                        if (ok)
                        {
                            cv_.hasFollow = false;
                            return;
                        }
                    }
                }
                double d = dist2(r.x, r.y, q.x, q.y);
                if (d > fl("cinejump", 3000))
                {
                    double follow = fl("cinefollow", 25);
                    double hold = fl("cinehold", 6);
                    if (lrPull("cine", follow, hold, fmt("host_dist_%.0fm", d / 100)))
                    {
                        cv_.hasFollow = false;
                        log(fmt("travel.cine_follow dist_cm=%.0f leash_m=%s hold_s=%s", d, luaNum(follow).c_str(),
                                luaNum(hold).c_str()));
                    }
                }
            }
        }
    }
}

bool Travel::cineRestore(const std::string &why)
{
    if (!cv_.fz)
        return false;
    Freeze F = *cv_.fz;
    cv_.fz.reset();
    std::string r;
    if (env_->pawnValid())
    {
        auto add = [&](const std::string &s) { r += " " + s; };
        if (F.move && !env_->lifeDownFrozen())
            add(std::string("mov=") + (env_->setMovementMode(1) ? "1" : "0"));
        if (F.input && *F.input)
            add(std::string("input=") + (env_->enableInput() ? "1" : "0"));
        if (!F.god.empty() && !env_->emGodHeld())
            add(std::string("god=") + (env_->unkillableOff(F.god) ? "1" : "0"));
    }
    log(fmt("travel.cine_unfreeze why=%s dur_s=%.1f%s", lfQuote(why).c_str(), env_->now() - F.at, r.c_str()));
    return true;
}

void Travel::cineFreeze()
{
    double now = env_->now();
    if (env_->isHost() && fl("cinetest", 0) != 1)
        return;
    bool want = false;
    std::string why = "cinematic_end";
    if (fl("cine", 0) != 1 || fl("cinefreeze", 1) != 1)
        why = "cine_off";
    else if (!env_->peerUp())
        why = "peer_silent";
    else if (!mqOk())
        why = "non_main_quest";
    else if (cv_.rc || now < cv_.hideUntil)
        want = true;
    if (!want)
        cv_.fzBlock = false;
    if (want && cv_.fzBlock)
        return;
    double cinemax = fl("cinemax", 180);
    if (want && cv_.fz && now - cv_.fz->at > cinemax)
    {
        cineRestore("timeout_" + luaNum(cinemax) + "s");
        cv_.fzBlock = true;
        return;
    }
    if (!want)
    {
        if (cv_.fz)
            cineRestore(why);
        return;
    }
    if (!env_->pawnValid())
        return;
    if (!cv_.fz)
    {
        cv_.fz = Freeze();
        cv_.fz->at = now;
        log("travel.cine_freeze act=start");
    }
    Freeze &F = *cv_.fz;
    std::uint64_t addr = env_->pawnAddr();
    if (!F.hasAddr || F.addr != addr)
    {
        F.hasAddr = true;
        F.addr = addr;
        double hp = 0;
        bool gotHp = env_->getHP(hp);
        F.hp.reset();
        if (gotHp && hp > 0)
            F.hp = hp;
        F.move = env_->disableMovement();
        if (fl("cineinput", 0) == 1)
            F.input = env_->disableInput();
        if (fl("cinegod", 1) == 1)
            F.god = env_->unkillableOn();
        log(fmt("travel.cine_freeze act=apply mov=%d input=%s god=%s hp=%s", F.move ? 1 : 0,
                F.input ? (*F.input ? "1" : "0") : "nil", F.god.empty() ? "nil" : lfQuote(F.god).c_str(),
                F.hp ? luaFloat(*F.hp).c_str() : "nil"));
    }
    if (env_->movementMode() != 0)
        env_->disableMovement();
    if (F.hp)
    {
        double hp = 0;
        if (env_->getHP(hp))
        {
            if ((hp > 0 || !F.god.empty()) && hp < *F.hp)
            {
                env_->forceSetHP(*F.hp);
                F.held += 1;
            }
        }
    }
    double b = 0;
    if (env_->getBleeding(b) && b > 0)
        env_->forceSetBleeding(0.0);
    env_->dmgProtectUntil(now + 1);
}

void Travel::shutdown()
{
    cineRestore("module_shutdown");
    tpfEnd(nullptr);
    cjCauseAt_.clear();
    cjScene_.clear();
    cjSceneAt_ = -1e9;
    cjStartAt_.clear();
}

void Travel::cjTables()
{
    if (cjLoaded_ && !cjAnnounced_)
    {
        cjAnnounced_ = true;
        log("travel.cjoin act=tables_loaded");
    }
}

bool Travel::cjBeside(double x, double y, double z, const char *why)
{
    double off = fl("cjoff", 150);
    double tx = x + off, tz = z + 50;
    if (fl("tpfloor", 0) == 1)
        return tpfNow(tx - off, y, tz - 50, std::nullopt, why);
    return env_->pawnSetLocation(tx, y, tz);
}

double Travel::cjBeforeStart(const std::string &sid)
{
    if (fl("cjoin", 0) != 1 || !mqSid(sid))
        return 0;
    cjTables();
    if (!cjLoaded_)
        return 0;
    auto it = cj_.scene.find(sid);
    if (it == cj_.scene.end() || it->second.tpFirst)
        return 0;
    // A scene start that fires again within the window is a looping sequence (a flyby, an ambient
    // loop), not a cutscene: only its first start may move the far player. Every start refreshes the
    // stamp, so a loop stays suppressed for as long as it keeps firing. A new local pawn (a load or
    // a reload) forgets every stamp, so a cutscene replayed after a reload pulls again.
    const std::uint64_t pawn = env_->pawnAddr();
    if (pawn != cjStartPawn_)
    {
        cjStartAt_.clear();
        cjStartPawn_ = pawn;
    }
    const double now = env_->now();
    auto [st, fresh] = cjStartAt_.try_emplace(sid, CjStart{now, 0});
    const double prev = st->second.at;
    st->second.at = now;
    if (!fresh && now - prev < fl("cjloopwin", 600))
    {
        const int rep = ++st->second.repeats;
        if (rep <= 3 || rep % 20 == 0)
            log(fmt("travel.cjoin ok=0 act=before_start why=repeat gap_s=%.1f n=%d sid=%s", now - prev,
                    st->second.repeats, lfQuote(sid).c_str()));
        return 0;
    }
    st->second.repeats = 0;
    Remote r;
    bool hr = env_->remoteIn("cj68", r);
    Vec3 p;
    bool hp = env_->pawnValid() && env_->pawnPos(p);
    if (!(hr && hp) || env_->now() - r.recv > 1)
        return 0;
    if (dist3(p, r.x, r.y, r.z) <= fl("cjoinm", 1500))
        return 0;
    bool ok = cjBeside(r.x, r.y, r.z, "cjoin_scene");
    log(fmt("travel.cjoin ok=%d act=before_start sid=%s", ok ? 1 : 0, lfQuote(sid).c_str()));
    return ok ? fl("cjdelay", 0.7) : 0;
}

bool Travel::cjOnRemoteCause(const std::string &cause)
{
    if (fl("cjoin", 0) != 1 || !mqSid(cause))
        return false;
    cjTables();
    if (!cjLoaded_)
        return false;
    auto it = cj_.lead.find(cause);
    if (it == cj_.lead.end() || it->second.tpOnPath)
        return false;
    const double now = env_->now();
    // The same remote cause arrives from every trigger replica and can be replayed on a
    // retransmit. A teleport is expensive and disorienting, so accept one per cause per
    // cooldown and never yank the host twice for a scene it is already inside.
    const double cd = fl("cjcooldown", 30);
    auto ca = cjCauseAt_.find(cause);
    if (ca != cjCauseAt_.end() && now - ca->second < cd)
    {
        log(fmt("travel.cjoin ok=0 why=cause_cooldown cause=%s rem_s=%.0f", lfQuote(cause).c_str(),
                cd - (now - ca->second)));
        return false;
    }
    const double hold = fl("cjscenehold", 30);
    if (!cjScene_.empty() && it->second.scene == cjScene_ && now - cjSceneAt_ < hold)
    {
        log(fmt("travel.cjoin ok=0 why=scene_active cause=%s scene=%s rem_s=%.0f", lfQuote(cause).c_str(),
                lfQuote(cjScene_).c_str(), hold - (now - cjSceneAt_)));
        return false;
    }
    Remote r;
    bool hr = env_->remoteIn("cj68", r);
    Vec3 p;
    bool hp = env_->pawnValid() && env_->pawnPos(p);
    if (!(hr && hp) || env_->now() - r.recv > 1)
        return false;
    if (dist3(p, r.x, r.y, r.z) <= fl("cjoinm", 1500))
        return false;
    bool ok = cjBeside(r.x, r.y, r.z, "cjoin_scene");
    if (ok)
    {
        cjCauseAt_[cause] = now;
        cjScene_ = it->second.scene;
        cjSceneAt_ = now;
    }
    log(fmt("travel.cjoin ok=%d act=remote_cause cause=%s scene=%s", ok ? 1 : 0, lfQuote(cause).c_str(),
            lfQuote(it->second.scene).c_str()));
    return ok;
}

std::optional<double> Travel::tpfFloor(double x, double y, double z)
{
    TraceHit t = env_->trace(x, y, z + 60, x, y, z - 300);
    if (t.ok && t.hit && t.hasZ && std::fabs(t.z - (z - 90)) <= 150)
        return t.z;
    return std::nullopt;
}

Travel::Spot Travel::tpfSpot(double x, double y, double z, std::optional<double> yaw)
{
    double b = fl("tpfback", 100);
    if (b > 0 && yaw)
    {
        double a = rad(*yaw + 180);
        double bx = x + std::cos(a) * b, by = y + std::sin(a) * b;
        TraceHit blk = env_->trace(x, y, z + 60, bx, by, z + 60);
        bool clear = blk.ok && !blk.hit;
        std::optional<double> fz;
        if (clear)
            fz = tpfFloor(bx, by, z);
        if (fz)
            return {bx, by, z + 10, "behind", fmt("clear_floor_%.0f", *fz)};
        std::string tr = clear ? "behind_no_floor" : (blk.ok ? "behind_wall" : "behind_no_trace");
        return {x, y, z + 10, "peer_pos", tr};
    }
    return {x, y, z + 10, "peer_pos", "no_yaw_or_back"};
}

std::vector<Travel::Cand> Travel::tpfCands(double x, double y, std::optional<double> yaw)
{
    double b = fl("tpfback", 100), r = fl("tpfring", 150), y0 = yaw ? *yaw : 0;
    std::vector<Cand> C;
    struct Dir
    {
        double ang;
        const char *name;
    };
    const Dir dirs[] = {{180, "behind"}, {-90, "left"}, {90, "right"}, {0, "front"}};
    for (const Dir &d : dirs)
    {
        if (b > 0)
        {
            double a = rad(y0 + d.ang);
            C.push_back({x + std::cos(a) * b, y + std::sin(a) * b, d.name});
        }
    }
    if (r > 0)
    {
        for (int k = 0; k <= 7; ++k)
        {
            double a = rad(y0 + 180 + k * 45);
            C.push_back({x + std::cos(a) * r, y + std::sin(a) * r, "ring_" + luaNum(r) + "_" + std::to_string(k + 1)});
        }
    }
    C.push_back({x, y, "peer_pos"});
    return C;
}

Travel::FitResult Travel::tpfFit(double x, double y, double z, std::optional<double> yaw, bool floor,
                                 const std::string &why)
{
    double rotYaw = yaw ? *yaw : 0;
    double py = 0;
    if (env_->pawnYaw(py))
        rotYaw = py;
    std::vector<Cand> C = tpfCands(x, y, yaw);
    int nt = 0, ns = 0;
    for (size_t n = 0; n < C.size(); ++n)
    {
        const Cand &c = C[n];
        bool skip = false;
        if (c.x != x || c.y != y)
        {
            TraceHit w = env_->trace(x, y, z + 60, c.x, c.y, z + 60);
            if (w.ok && w.hit)
                skip = true;
            else if (floor && !tpfFloor(c.x, c.y, z))
                skip = true;
        }
        if (skip)
        {
            ++ns;
            continue;
        }
        ++nt;
        if (env_->pawnTeleportTo(c.x, c.y, z + 10, rotYaw))
        {
            Vec3 q;
            if (!env_->pawnPos(q))
                q = {c.x, c.y, z + 10};
            log(fmt("travel.tpf_fit ok=1 why=%s try=%d label=%s refused=%d skipped=%d x=%.0f y=%.0f z=%.0f",
                    lfQuote(why).c_str(), static_cast<int>(n + 1), c.label.c_str(), nt - 1, ns, q.x, q.y, q.z));
            return {true, q.x, q.y, q.z, c.label};
        }
    }
    Vec3 q;
    if (!env_->pawnPos(q))
        q = {0, 0, 0};
    log(fmt("travel.tpf_fit ok=0 why=%s tries=%d skipped=%d x=%.0f y=%.0f z=%.0f", lfQuote(why).c_str(), nt, ns, q.x,
            q.y, q.z));
    return {false, q.x, q.y, q.z, "stayed"};
}

void Travel::tpfEnd(const char *why)
{
    if (!tpf_.job)
        return;
    TpfJob J = *tpf_.job;
    tpf_.job.reset();
    if (J.src)
        env_->destroyActor(J.src);
    if (why)
        log("travel.tpf_end tag=" + lfQuote(J.why) + " why=" + lfQuote(why));
}

bool Travel::tpfStart(double x, double y, double z, std::optional<double> yaw, const std::string &why)
{
    if (tpf_.job)
        return false;
    if (!env_->inWorld(x, y, z))
    {
        log("travel.tpf_start ok=0 why=out_of_world tag=" + lfQuote(why));
        return false;
    }
    ActorRef src = env_->spawnStreamingSource(x, y, z + 500);
    double now = env_->now();
    tpf_.n += 1;
    TpfJob J;
    J.why = why;
    J.x = x;
    J.y = y;
    J.z = z;
    J.hasYaw = yaw.has_value();
    J.yaw = yaw ? *yaw : 0;
    J.t0 = now;
    J.next = now + 1;
    J.stage = "wait";
    J.src = src;
    J.srcX = x;
    J.srcY = y;
    J.srcZ = z + 500;
    tpf_.job = J;
    log(fmt("travel.tpf_start ok=1 tag=%s n=%d x=%.0f y=%.0f z=%.0f", lfQuote(why).c_str(), tpf_.n, x, y, z));
    return true;
}

bool Travel::tpfNow(double ax, double ay, double az, std::optional<double> yaw, const std::string &why)
{
    if (!env_->pawnValid())
        return false;
    tpfEnd(tpf_.job ? ("replaced_by_" + why).c_str() : nullptr);
    if (!yaw)
    {
        Remote r;
        if (env_->remoteIn("tpfloor", r) && (r.x - ax) * (r.x - ax) + (r.y - ay) * (r.y - ay) < 250000 && r.hasYaw)
            yaw = r.yaw;
    }
    bool fly = !tpfFloor(ax, ay, az).has_value();
    double tx, ty, tz;
    std::string how, tr;
    if (fly)
    {
        tx = ax;
        ty = ay;
        tz = az + 10;
        how = "peer_pos";
        tr = "peer_floor_unloaded";
    }
    else
    {
        Spot s = tpfSpot(ax, ay, az, yaw);
        tx = s.x;
        ty = s.y;
        tz = s.z;
        how = s.how;
        tr = s.tr;
    }
    bool ok;
    bool fit = fl("tpfit", 0) == 1 && !fly;
    if (fit)
    {
        FitResult f = tpfFit(ax, ay, az, yaw, true, why);
        ok = f.ok;
        tx = f.x;
        ty = f.y;
        tz = f.z;
        how = f.label;
        tr = "k2_teleport_to";
    }
    else
    {
        ok = env_->pawnSetLocation(tx, ty, tz);
    }
    if (fly)
    {
        env_->setMovementMode(5);
        double now = env_->now();
        tpf_.n += 1;
        TpfJob J;
        J.why = why;
        J.x = ax;
        J.y = ay;
        J.z = az;
        J.t0 = now;
        J.next = now + 1;
        J.hasYaw = yaw.has_value();
        J.yaw = yaw ? *yaw : 0;
        J.stage = "land";
        J.tx = tx;
        J.ty = ty;
        J.tz = tz;
        J.aside = true;
        tpf_.job = J;
    }
    log(fmt("travel.tpf_now ok=%d why=%s how=%s fly=%d tr=%s x=%.0f y=%.0f z=%.0f peer_z=%.0f dz_cm=%.0f", ok ? 1 : 0,
            lfQuote(why).c_str(), how.c_str(), fly ? 1 : 0, lfQuote(tr).c_str(), tx, ty, tz, az, tz - az));
    return ok;
}

bool Travel::tpfLeash(double x, double y, double z)
{
    if (fl("tpfloor", 0) != 1 || !role_client())
        return false;
    if (tpf_.job)
        return true;
    double ax = x - 300, ay = y, az = z;
    std::optional<double> yaw;
    Remote r;
    if (env_->remoteIn("tpfloor", r) && r.hasYaw && std::fabs(r.x + 300 - x) < 5 && std::fabs(r.y - y) < 5)
        yaw = r.yaw;
    tpfStart(ax, ay, az, yaw, "leash");
    return true;
}

void Travel::tpfStep(TpfJob &J, double now)
{
    if (J.stage == "wait")
    {
        J.w += 1;
        Remote r;
        if (env_->remoteIn("tpfloor", r) && now - r.recv < 2 && env_->inWorld(r.x, r.y, r.z))
        {
            J.x = r.x;
            J.y = r.y;
            J.z = r.z;
            if (r.hasYaw)
            {
                J.yaw = r.yaw;
                J.hasYaw = true;
            }
            double dx = J.x - J.srcX, dy = J.y - J.srcY;
            if (J.src && dx * dx + dy * dy > 1500.0 * 1500.0)
            {
                if (env_->moveActor(J.src, J.x, J.y, J.z + 500))
                {
                    J.srcX = J.x;
                    J.srcY = J.y;
                    J.srcZ = J.z + 500;
                }
            }
        }
        bool loaded = tpfFloor(J.x, J.y, J.z).has_value();
        int ready = loaded ? 1 : env_->streamReady(J.x, J.y, J.z, fl("tpfsr", 2000));
        if (ready != 1 && J.w < static_cast<int>(fl("tpfwait", 40)))
            return;
        std::optional<double> jy = J.hasYaw ? std::optional<double>(J.yaw) : std::nullopt;
        double tx = J.x, ty = J.y, tz = J.z + 10;
        std::string how = "peer_pos", tr = ready == 1 ? "stream_ready_no_local_coll" : "stream_unloaded";
        if (loaded)
        {
            Spot s = tpfSpot(J.x, J.y, J.z, jy);
            tx = s.x;
            ty = s.y;
            tz = s.z;
            how = s.how;
            tr = s.tr;
        }
        bool ok;
        bool fit = fl("tpfit", 0) == 1 && loaded;
        if (fit)
        {
            FitResult f = tpfFit(J.x, J.y, J.z, jy, true, J.why);
            ok = f.ok;
            tx = f.x;
            ty = f.y;
            tz = f.z;
            how = f.label;
            tr = "k2_teleport_to";
        }
        else
        {
            ok = env_->pawnSetLocation(tx, ty, tz);
        }
        if (!ok && fit)
        {
            std::string m = fmt("no_free_spot_after_%ds", J.w);
            tpfEnd(m.c_str());
            env_->setMovementMode(1);
            return;
        }
        if (!loaded)
            env_->setMovementMode(5);
        J.tx = tx;
        J.ty = ty;
        J.tz = tz;
        J.aside = !loaded;
        J.stage = "land";
        log(fmt(
            "travel.tpf_step ok=%d why=%s wait_s=%d how=%s fly=%d tr=%s x=%.0f y=%.0f z=%.0f peer_z=%.0f dz_cm=%.0f",
            ok ? 1 : 0, lfQuote(J.why).c_str(), J.w, how.c_str(), loaded ? 0 : 1, lfQuote(tr).c_str(), tx, ty, tz, J.z,
            tz - J.z));
        return;
    }
    J.m += 1;
    Vec3 q;
    if (!env_->pawnPos(q))
        return;
    if (q.z < J.tz - 3000 && J.falls < 3)
    {
        J.falls += 1;
        J.tx = J.x;
        J.ty = J.y;
        J.tz = J.z + 10;
        J.aside = true;
        env_->pawnSetLocation(J.tx, J.ty, J.tz);
        env_->setMovementMode(5);
        log(fmt("travel.tpf_fall why=%s z_cm=%.0f falls=%d", lfQuote(J.why).c_str(), q.z, J.falls));
        return;
    }
    std::optional<double> g = tpfFloor(q.x, q.y, q.z);
    if (g && J.aside && fl("tpfit", 0) == 1)
    {
        std::optional<double> jy = J.hasYaw ? std::optional<double>(J.yaw) : std::nullopt;
        FitResult f = tpfFit(J.x, J.y, J.z, jy, true, J.why + "_floor_ready");
        if (f.ok)
            q = {f.x, f.y, f.z};
    }
    if (!g && J.aside)
    {
        Remote r;
        if (env_->remoteIn("tpfloor", r) && now - r.recv < 2 && env_->inWorld(r.x, r.y, r.z))
        {
            std::optional<double> jy =
                r.hasYaw ? std::optional<double>(r.yaw) : (J.hasYaw ? std::optional<double>(J.yaw) : std::nullopt);
            std::optional<double> rf = tpfFloor(r.x, r.y, r.z);
            double rfx = r.x, rfy = r.y;
            bool rfCand = false;
            if (!rf)
            {
                for (const Cand &c : tpfCands(r.x, r.y, jy))
                {
                    if (c.x != r.x || c.y != r.y)
                    {
                        TraceHit w = env_->trace(r.x, r.y, r.z + 60, c.x, c.y, r.z + 60);
                        if (w.ok && w.hit)
                            continue;
                    }
                    TraceHit ft = env_->trace(c.x, c.y, r.z + 80, c.x, c.y, r.z - 350);
                    if (ft.ok && ft.hit && ft.hasZ && std::fabs(ft.z - (r.z - 90)) <= 220)
                    {
                        rf = ft.z;
                        rfx = c.x;
                        rfy = c.y;
                        rfCand = true;
                        break;
                    }
                }
            }
            bool moved = dist3(q, r.x, r.y, r.z) > 500.0;
            if (rf || moved)
            {
                J.x = r.x;
                J.y = r.y;
                J.z = r.z;
                if (r.hasYaw)
                {
                    J.yaw = r.yaw;
                    J.hasYaw = true;
                }
                jy = J.hasYaw ? std::optional<double>(J.yaw) : std::nullopt;
                if (rf)
                {
                    double landZ = rfCand ? (*rf + 90) : J.z;
                    if (fl("tpfit", 0) == 1)
                    {
                        FitResult f = tpfFit(rfx, rfy, landZ, jy, true, J.why + "_floor_ready");
                        if (f.ok)
                            q = {f.x, f.y, f.z};
                        else
                        {
                            Spot s =
                                rfCand ? Spot{rfx, rfy, landZ, "cand_floor", "elevated"} : tpfSpot(J.x, J.y, J.z, jy);
                            env_->pawnSetLocation(s.x, s.y, s.z);
                            q = {s.x, s.y, s.z};
                        }
                    }
                    else
                    {
                        Spot s = rfCand ? Spot{rfx, rfy, landZ, "cand_floor", "elevated"} : tpfSpot(J.x, J.y, J.z, jy);
                        env_->pawnSetLocation(s.x, s.y, s.z);
                        q = {s.x, s.y, s.z};
                    }
                    g = rf;
                }
                else
                {
                    J.tx = J.x;
                    J.ty = J.y;
                    J.tz = J.z + 10;
                    env_->pawnSetLocation(J.tx, J.ty, J.tz);
                    env_->setMovementMode(5);
                    q = {J.tx, J.ty, J.tz};
                }
            }
        }
        if (!g)
        {
            TraceHit dt = env_->trace(q.x, q.y, q.z + 60, q.x, q.y, q.z - 20000);
            if (dt.ok && dt.hit && dt.hasZ)
            {
                double landZ = dt.z + 90;
                Remote r2;
                double oz = (env_->remoteIn("tpfloor", r2) && now - r2.recv < 2) ? r2.z : J.z;
                // Hold FLY near peer_z for ~8s so elevated StaticMesh roofs stream in before dropping to deep terrain.
                if (std::fabs(landZ - oz) <= 250.0 || J.m >= 8)
                {
                    std::optional<double> jy = J.hasYaw ? std::optional<double>(J.yaw) : std::nullopt;
                    if (fl("tpfit", 0) == 1)
                    {
                        FitResult f = tpfFit(q.x, q.y, landZ, jy, true, J.why + "_deep_floor");
                        if (f.ok)
                            q = {f.x, f.y, f.z};
                        else
                        {
                            env_->pawnSetLocation(q.x, q.y, landZ);
                            q.z = landZ;
                        }
                    }
                    else
                    {
                        env_->pawnSetLocation(q.x, q.y, landZ);
                        q.z = landZ;
                    }
                    g = dt.z;
                }
            }
        }
    }
    if (g || J.m >= 60)
    {
        env_->setMovementMode(1);
        Remote r;
        bool hr = env_->remoteIn("tpfloor", r);
        double oz = hr ? r.z : J.z;
        log(fmt("travel.tpf_arrive why=%s dur_s=%.0f z_cm=%.0f peer_z_cm=%.0f dz_cm=%.0f floor=%d same_floor=%d",
                lfQuote(J.why).c_str(), now - J.t0, q.z, oz, q.z - oz, g.has_value() ? 1 : 0,
                std::fabs(q.z - oz) <= 150 ? 1 : 0));
        tpfEnd(nullptr);
    }
}

void Travel::tpfTick()
{
    double now = env_->now();
    if (fl("tpfloor", 0) != 1)
    {
        if (tpf_.job)
        {
            tpfEnd("tpfloor_off");
            if (env_->pawnValid())
                env_->setMovementMode(1);
        }
        return;
    }
    if (!tpf_.job || now < tpf_.job->next)
        return;
    tpf_.job->next = now + 1;
    bool pawnOk = env_->pawnValid();
    if (now - tpf_.job->t0 > fl("tpfwait", 40) + 75)
    {
        tpfEnd("timeout");
        if (pawnOk)
            env_->setMovementMode(1);
        return;
    }
    if (pawnOk)
    {
        TpfJob J = *tpf_.job;
        tpfStep(J, now);
        if (tpf_.job)
            *tpf_.job = J;
    }
}

void Travel::cfollowTick()
{
    if (!role_client())
        return;
    Remote r;
    if (!env_->remoteIn("cfollow/cfall", r))
        return;
    if (!env_->peerUp())
        return;
    double now = env_->now();
    if (now - r.recv > 3)
        return;
    if (!env_->pawnValid())
        return;
    Vec3 p;
    if (!env_->pawnPos(p))
        return;
    if (fl("cfall", 1) == 1)
    {
        bool falling = false;
        env_->isFalling(falling);
        if (falling)
        {
            if (!hasCfFall_)
            {
                hasCfFall_ = true;
                cfFallT_ = now;
            }
        }
        else
        {
            hasCfFall_ = false;
        }
        if (hasCfFall_ && now - cfFallT_ >= fl("cfallsec", 3) && p.z < r.z - fl("cfallm", 30) * 100)
        {
            hasCfFall_ = false;
            bool ok;
            if (fl("tpfloor", 0) == 1)
                ok = tpfNow(r.x, r.y, r.z, r.hasYaw ? std::optional<double>(r.yaw) : std::nullopt, "cfall");
            else
                ok = env_->pawnSetLocation(r.x + 100, r.y, r.z + 150);
            bool okS = env_->stopMovement();
            log(fmt("travel.cfall ok=%d stop=%d z_cm=%.0f host_z_cm=%.0f", ok ? 1 : 0, okS ? 1 : 0, p.z, r.z));
            return;
        }
    }
    if (fl("cfollow", 0) != 1)
        return;
    bool f = false;
    env_->isFalling(f);
    if (f)
        return;
    double dx = r.x - p.x, dy = r.y - p.y;
    double d = std::sqrt(dx * dx + dy * dy);
    double keep = fl("cfollowm", 30) * 100;
    if (d <= keep)
        return;
    double step = std::min(fl("cfollowstep", 3) * 100, d - keep);
    double nx = p.x + dx / d * step, ny = p.y + dy / d * step;
    bool ok = env_->pawnSetLocation(nx, ny, p.z + fl("cfollowlift", 100));
    if (!ok)
        log("travel.cfollow ok=0 err=pawn_set_location");
    else if (cfLog_ < now)
    {
        cfLog_ = now + 2;
        log(fmt("travel.cfollow ok=1 dist_cm=%.0f step_cm=%.0f", d, step));
    }
}

const char *Travel::ftNear(double x, double y, double z, double &dist)
{
    const char *best = nullptr;
    bool have = false;
    double bd = 0;
    for (const s2m::hubs::HubPoint &g : s2m::hubs::kHubs)
    {
        double d = std::sqrt((x - g.x) * (x - g.x) + (y - g.y) * (y - g.y) + (z - g.z) * (z - g.z));
        if (!have || d < bd)
        {
            best = g.sid;
            bd = d;
            have = true;
        }
    }
    dist = bd;
    return best;
}

bool Travel::ftMe(Vec3 &out)
{
    return env_->pawnValid() && env_->pawnPos(out);
}

bool Travel::ftRemote(double now, double maxAge, Vec3 &out)
{
    Remote r;
    int v = ft_.pend ? ft_.pend->view : 0;
    if ((v == 0 ? env_->remoteIn("ft", r) : env_->remoteInV(v, "ft", r)) && now - r.recv < maxAge)
    {
        out = {r.x, r.y, r.z};
        return true;
    }
    return false;
}

std::string Travel::ftLockNow()
{
    return ftLock(env_->now());
}

void Travel::ftSuppress(double secs)
{
    if (secs <= 0 || !env_)
        return;
    ft_.selfUntil = std::max(ft_.selfUntil, env_->now() + secs);
}

std::string Travel::ftLock(double now)
{
    if (env_->pcCinematicLocked())
        return "cinematic";
    if (!env_->dialogValid() || now - ft_.dwAt > 2)
    {
        ft_.dwAt = now;
        env_->dialogRescan();
    }
    if (env_->dialogValid() && env_->dialogVisible())
        return "dialog";
    if (cv_.fz)
        return "frozen_host_cinematic";
    if (env_->ndDead() || env_->lifeDown())
        return "dead_or_downed";
    return "";
}

void Travel::ftPark(bool on, const std::string &why)
{
    if (on)
    {
        ft_.hasPark = true;
        ft_.park = why;
        lrSet("ft_park", 1e9, -1, why, false);
    }
    else if (ft_.hasPark)
    {
        ft_.hasPark = false;
        ft_.park.clear();
        lrDrop("ft_park", why);
    }
}

void Travel::ftSee(double now)
{
    Vec3 q;
    if (!ftMe(q))
        return;
    FtLp cur;
    cur.p = q;
    cur.addr = env_->pawnAddr();
    bool hadLp = ft_.hasLp;
    FtLp L = ft_.lp;
    ft_.lp = cur;
    ft_.hasLp = true;
    if (!hadLp)
        return;
    double d = dist3(q, L.p.x, L.p.y, L.p.z);
    if (d < fl("ftjump", 30000))
        return;
    double dd = 0;
    const char *sid = ftNear(q.x, q.y, q.z, dd);
    std::string why;
    if (dd > fl("ftrad", 10000))
        why = "far_from_hub";
    else if (cur.addr != L.addr && fl("ftpawn", 0) != 1)
        why = "pawn_changed";
    else if (now < ft_.selfUntil)
        why = "self_tp";
    else
    {
        Vec3 r;
        if (ftRemote(now, 2, r) && dist3(r, q.x, q.y, q.z) <= fl("ftnear", 5000))
            why = "peer_already_near";
    }
    log(fmt("travel.ft_see act=%s why=%s sid=%s jump_cm=%.0f hub_dist_cm=%.0f", why.empty() ? "candidate" : "skip",
            why.empty() ? "fast_travel" : why.c_str(), sid, d, dd));
    if (why.empty())
    {
        FtCand c;
        c.sid = sid;
        c.at = now;
        c.d = d;
        ft_.cand = c;
        ft_.dlgAt = -1000;
    }
}

void Travel::ftSend(double now)
{
    if (!ft_.cand)
        return;
    FtCand C = *ft_.cand;
    if (now - C.at < fl("ftsettle", 3))
        return;
    if (ft_.lk == "cinematic" && now - C.at < 30)
        return;
    Vec3 q;
    if (!ftMe(q))
        return;
    double dd = 0;
    const char *sid = ftNear(q.x, q.y, q.z, dd);
    if (C.sid != sid || dd > fl("ftrad", 10000))
    {
        ft_.cand.reset();
        log("travel.ft_send ok=0 why=left_hub sid=" + lfQuote(C.sid));
        return;
    }
    ft_.seq += 1;
    ft_.ev = fmt("#FT:%d,%s,%.0f,%.0f,%.0f,%lld", ft_.seq, C.sid.c_str(), q.x, q.y, q.z, env_->unixTime());
    ft_.evUntil = now + fl("ftkeep", 30);
    FtMine m;
    m.at = now;
    m.sid = C.sid;
    m.seq = ft_.seq;
    ft_.mine = m;
    ft_.cand.reset();
    log(fmt("travel.ft_send ok=1 seq=%d sid=%s jump_cm=%.0f", ft_.seq, C.sid.c_str(), C.d));
}

void Travel::ftWaitOther(double now)
{
    if (!ft_.mine)
        return;
    FtMine Mi = *ft_.mine;
    Vec3 q, r;
    bool hq = ftMe(q);
    bool hr = ftRemote(now, 1, r);
    if (hq && hr && dist3(q, r.x, r.y, r.z) <= fl("ftnear", 5000))
    {
        log(fmt("travel.ft_wait ok=1 sid=%s dist_cm=%.0f dur_s=%.0f", Mi.sid.c_str(), dist3(q, r.x, r.y, r.z),
                now - Mi.at));
        ft_.mine.reset();
    }
    else if (now - Mi.at > 2 * fl("ftwait", 45))
    {
        log(fmt("travel.ft_wait ok=0 why=timeout sid=%s dur_s=%.0f", Mi.sid.c_str(), now - Mi.at));
        ft_.mine.reset();
    }
}

int Travel::ftNv()
{
    if (!env_->isHost() || !env_->hub() || fl("mcft", 1) != 1)
        return 1;
    return std::max(1, std::min(4, env_->views()));
}

void Travel::ftIn(double now)
{
    int nv = ftNv();
    for (int v = 0; v < nv; ++v)
    {
        std::string sg;
        if (!(v == 0 ? env_->x1part("FT", sg) : env_->x1partV(v, "FT", sg)))
            continue;
        ftInV(now, v, sg);
    }
}

void Travel::ftInV(double now, int v, const std::string &sg)
{
    size_t i = 0;
    size_t j = spanWhile(sg, i, isDigit);
    if (j == i || j >= sg.size() || sg[j] != ',')
        return;
    std::string seq = sg.substr(i, j - i);
    i = j + 1;
    j = spanWhile(sg, i, wordChar);
    if (j == i || j >= sg.size() || sg[j] != ',')
        return;
    std::string sid = sg.substr(i, j - i);
    i = j + 1;
    std::string nums[3];
    for (int k = 0; k < 3; ++k)
    {
        size_t s = i;
        if (i < sg.size() && sg[i] == '-')
            ++i;
        size_t e = spanWhile(sg, i, numChar);
        if (e == i || e >= sg.size() || sg[e] != ',')
            return;
        nums[k] = sg.substr(s, e - s);
        i = e + 1;
    }
    j = spanWhile(sg, i, isDigit);
    if (j == i)
        return;
    std::string ts = sg.substr(i, j - i);
    std::string opid;
    if (j < sg.size() && sg[j] == ',')
    {
        size_t k = spanWhile(sg, j + 1, isDigit);
        if (k > j + 1)
            opid = sg.substr(j + 1, k - j - 1);
    }
    std::string key = seq + "@" + ts;
    std::string &rk = v == 0 ? ft_.rkey : ft_.rkeyV[v & 3];
    if (key == rk)
        return;
    rk = key;
    int nv = ftNv();
    std::string pidKv = nv > 1 ? fmt(" pid=%d", env_->viewPid(v)) : std::string();
    if (!opid.empty() && !env_->isHost() && fl("mcft", 1) == 1 && std::atoi(opid.c_str()) == env_->myPid())
    {
        log("travel.ft_in act=echo_skip seq=" + seq + " sid=" + lfQuote(sid));
        return;
    }
    long long age = env_->unixTime() - std::strtoll(ts.c_str(), nullptr, 10);
    if (age > fl("ftmaxage", 120))
    {
        log("travel.ft_in act=stale_skip seq=" + seq + " sid=" + lfQuote(sid) + " age_s=" + std::to_string(age));
        return;
    }
    const std::string *ownSid = nullptr;
    if (ft_.cand)
        ownSid = &ft_.cand->sid;
    else if (ft_.mine && now - ft_.mine->at < fl("ftkeep", 30))
        ownSid = &ft_.mine->sid;
    if (ownSid)
    {
        if (env_->isHost())
        {
            log("travel.ft_in act=tie_host_wins mine=" + lfQuote(*ownSid) + " peer=" + lfQuote(sid) + pidKv);
            return;
        }
        log("travel.ft_in act=tie_follow_host host=" + lfQuote(sid) + " mine=" + lfQuote(*ownSid));
    }
    if (nv > 1 && ft_.pend && ft_.pend->view != v)
    {
        log(fmt("travel.ft_in act=busy_skip%s seq=%s sid=%s active_sid=%s", pidKv.c_str(), seq.c_str(),
                lfQuote(sid).c_str(), lfQuote(ft_.pend->sid).c_str()));
        return;
    }
    ft_.cand.reset();
    ft_.mine.reset();
    FtPend P;
    P.seq = seq;
    P.sid = sid;
    P.x = std::strtod(nums[0].c_str(), nullptr);
    P.y = std::strtod(nums[1].c_str(), nullptr);
    P.z = std::strtod(nums[2].c_str(), nullptr);
    P.at = now;
    P.view = v;
    ft_.pend = P;
    log(fmt("travel.ft_in act=follow seq=%s sid=%s%s", seq.c_str(), lfQuote(sid).c_str(), pidKv.c_str()));
    env_->screen("s2m_travel_ft", "", 4.5);
    if (nv > 1)
    {
        ft_.seq += 1;
        ft_.ev = fmt("#FT:%d,%s,%s,%s,%s,%s,%d", ft_.seq, sid.c_str(), nums[0].c_str(), nums[1].c_str(),
                     nums[2].c_str(), ts.c_str(), env_->viewPid(v));
        ft_.evUntil = now + fl("ftkeep", 30);
        log(fmt("travel.ft_relay seq=%d%s sid=%s", ft_.seq, pidKv.c_str(), lfQuote(sid).c_str()));
    }
}

bool Travel::ftArrived(const Vec3 *q, double now, double t0)
{
    Vec3 r;
    bool hr = ftRemote(now, 2, r);
    bool have = q && hr;
    double d = have ? dist3(*q, r.x, r.y, r.z) : 0;
    bool ok = have && d <= fl("ftnear", 5000);
    log(fmt("travel.ft_arrived ok=%d dist_cm=%s dur_s=%.1f", ok ? 1 : 0, have ? fmt("%.0f", d).c_str() : "?",
            now - t0));
    return ok;
}

bool Travel::ftGround(double x, double y, double z)
{
    TraceHit t = env_->trace(x, y, z + 2000, x, y, z - 6000);
    return t.ok && t.hit && t.hasZ && std::fabs(t.z - z) < 3000;
}

void Travel::ftTpStep(double now)
{
    FtTp &T = *ft_.tp;
    if (T.tpf)
    {
        if (!tpf_.job)
        {
            Vec3 q;
            bool hq = ftMe(q);
            ftArrived(hq ? &q : nullptr, now, T.t0);
            ft_.pend.reset();
            ft_.tp.reset();
        }
        return;
    }
    if (now < T.next)
        return;
    T.next = now + 1;
    Vec3 q;
    bool hq = ftMe(q);
    auto go = [&](bool &okF) {
        bool ok = env_->pawnSetLocation(T.x, T.y, T.z + 100);
        okF = env_->setMovementMode(5);
        T.stage = "fly";
        T.t1 = now;
        return ok;
    };
    if (T.stage == "go")
    {
        bool okF;
        bool ok = go(okF);
        log(fmt("travel.ft_tp ok=%d fly=%d sid=%s x=%.0f y=%.0f z=%.0f", ok ? 1 : 0, okF ? 1 : 0,
                lfQuote(T.sid).c_str(), T.x, T.y, T.z));
    }
    else if (T.stage == "fly")
    {
        bool g = now - T.t1 >= 3 && ftGround(T.x, T.y, T.z);
        if (g || now - T.t1 >= fl("ftfly", 40))
        {
            bool okW = env_->setMovementMode(1);
            T.stage = "walk";
            T.t2 = now;
            log(fmt("travel.ft_walk ok=%d floor=%d dur_s=%.0f", okW ? 1 : 0, g ? 1 : 0, now - T.t1));
            if (!T.told)
            {
                T.told = true;
                ftArrived(hq ? &q : nullptr, now, T.t0);
                ft_.pend.reset();
            }
        }
    }
    else if (T.stage == "walk")
    {
        if (hq && q.z < T.z - 300 && T.falls < 2)
        {
            T.falls += 1;
            bool okF;
            bool ok = go(okF);
            log(fmt("travel.ft_fall ok=%d z_cm=%.0f target_z_cm=%.0f falls=%d", ok ? 1 : 0, q.z, T.z, T.falls));
        }
        else if (now - T.t2 >= 15)
        {
            ft_.tp.reset();
        }
    }
}

void Travel::ftFollow(double now)
{
    if (ft_.tp)
    {
        ftTpStep(now);
        return;
    }
    if (ft_.fol)
    {
        FtFol Fo = *ft_.fol;
        Vec3 q, r;
        bool hq = ftMe(q);
        bool hr = ftRemote(now, 1, r);
        if (hq && hr && dist3(q, r.x, r.y, r.z) <= fl("ftnear", 5000))
        {
            ftArrived(&q, now, Fo.t0);
            ft_.fol.reset();
            ft_.pend.reset();
        }
        else if (now > Fo.waitUntil)
        {
            ft_.fol.reset();
            if (ft_.pend && Fo.tries >= 3)
            {
                log("travel.ft_follow ok=0 why=giveup sid=" + lfQuote(ft_.pend->sid) +
                    " tries=" + std::to_string(Fo.tries));
                ft_.pend.reset();
            }
            else if (ft_.pend)
            {
                ft_.pend->tries = Fo.tries;
                log("travel.ft_follow act=retry wait_s=" + luaNum(fl("ftwait", 45)));
            }
        }
        return;
    }
    if (!ft_.pend)
        return;
    FtPend &P = *ft_.pend;
    if (now - P.at > fl("ftqmax", 300))
    {
        log("travel.ft_follow ok=0 why=queue_timeout sid=" + lfQuote(P.sid) + " held=" + lfQuote(P.held));
        ft_.pend.reset();
        return;
    }
    if (!ft_.lk.empty())
    {
        if (P.held != ft_.lk)
        {
            P.held = ft_.lk;
            log("travel.ft_follow act=hold why=" + lfQuote(ft_.lk));
        }
        return;
    }
    if (!P.held.empty())
    {
        log("travel.ft_follow act=resume prev_held=" + lfQuote(P.held));
        P.held.clear();
    }
    double tx = P.x, ty = P.y, tz = P.z;
    Vec3 r;
    if (ftRemote(now, 1, r) && dist3(r, P.x, P.y, P.z) <= fl("ftrad", 10000))
    {
        tx = r.x;
        ty = r.y;
        tz = r.z;
    }
    if (!env_->inWorld(tx, ty, tz))
    {
        log("travel.ft_follow ok=0 why=out_of_world");
        ft_.pend.reset();
        return;
    }
    Vec3 q;
    if (!ftMe(q))
        return;
    double d = dist3(q, tx, ty, tz);
    if (d <= fl("ftnear", 5000))
    {
        log(fmt("travel.ft_follow ok=1 why=already_there sid=%s dist_cm=%.0f", lfQuote(P.sid).c_str(), d));
        ft_.pend.reset();
        return;
    }
    ft_.selfUntil = now + fl("ftwait", 45) + 20;
    if (role_client())
    {
        double leash = fl("ftleash", 30);
        if (!lrPull("ft", leash, 1, P.sid))
            return;
        if (ft_.hasPark)
        {
            ft_.hasPark = false;
            ft_.park.clear();
            lrDrop("ft_park", "follow");
        }
        ft_.dlgAt = -1000;
        FtFol Fo;
        Fo.hasLow = true;
        Fo.lowUntil = now + 1;
        Fo.waitUntil = now + fl("ftwait", 45);
        Fo.t0 = now;
        Fo.tries = P.tries + 1;
        ft_.fol = Fo;
        log(fmt("travel.ft_follow act=leash sid=%s leash_m=%s dist_cm=%.0f tries=%d", lfQuote(P.sid).c_str(),
                luaNum(leash).c_str(), d, Fo.tries));
    }
    else if (fl("tpfloor", 0) == 1 && tpfStart(tx, ty, tz, std::nullopt, "ft_host_" + P.sid))
    {
        FtTp T;
        T.tpf = true;
        T.t0 = now;
        T.sid = P.sid;
        ft_.tp = T;
    }
    else
    {
        FtTp T;
        T.x = tx + fl("ftoff", 200);
        T.y = ty;
        T.z = tz;
        T.stage = "go";
        T.t0 = now;
        T.sid = P.sid;
        ft_.tp = T;
        ftTpStep(now);
    }
}

std::string Travel::outFt()
{
    if (fl("ftfollow", 0) != 1 || ft_.ev.empty() || env_->now() > ft_.evUntil)
        return "";
    return ft_.ev;
}

void Travel::ftTick()
{
    if (fl("ftfollow", 0) != 1)
    {
        bool held = ft_.hasPark || ft_.fol || ft_.tp || ft_.pend || ft_.cand || ft_.mine || ft_.hasLp;
        if (held)
        {
            if (ft_.hasPark)
                ftPark(false, "ftfollow_off");
            if (ft_.tp && env_->pawnValid())
                env_->setMovementMode(1);
            ft_.fol.reset();
            ft_.tp.reset();
            ft_.pend.reset();
            ft_.cand.reset();
            ft_.mine.reset();
            ft_.hasLp = false;
        }
        return;
    }
    double now = env_->now();
    if (now < ft_.nextAt)
        return;
    ft_.nextAt = now + 0.2;
    if (!env_->pawnValid())
        return;
    ft_.lk = ftLock(now);
    ftIn(now);
    ftSee(now);
    ftSend(now);
    ftWaitOther(now);
    ftFollow(now);
    if (role_client())
    {
        bool talk = ft_.lk == "dialog" || ft_.lk == "cinematic";
        if (talk)
            ft_.dlgAt = now;
        std::string want;
        if (!ft_.fol)
        {
            if (talk)
                want = ft_.lk;
            else if (now - ft_.dlgAt < fl("ftgrace", 15))
                want = "post_dialog_grace";
            else if (ft_.cand)
                want = "own_ft";
            else if (ft_.mine)
                want = "own_ft_wait_host";
        }
        if (!want.empty())
            ftPark(true, want);
        else if (ft_.hasPark)
            ftPark(false, ft_.fol ? "follow" : "free");
    }
}

void Travel::tickA()
{
    cineTick0();
    cineFreeze();
}

void Travel::tickB()
{
    cfollowTick();
    ftTick();
    lrApply();
    tpfTick();
}

} // namespace s2t

namespace
{
std::unique_ptr<s2t::Travel> g_travel;
}

void s2m_travel_init(s2t::Env *env, const std::string &cineTsvText)
{
    g_travel = std::make_unique<s2t::Travel>(env);
    g_travel->loadCine(cineTsvText);
}

bool s2m_travel_ready()
{
    return g_travel != nullptr;
}
void s2m_travel_tick_a()
{
    if (g_travel)
        g_travel->tickA();
}
void s2m_travel_tick_b()
{
    if (g_travel)
        g_travel->tickB();
}
std::string s2m_travel_out_v()
{
    return g_travel ? g_travel->outV() : std::string();
}
std::string s2m_travel_out_ft()
{
    return g_travel ? g_travel->outFt() : std::string();
}
bool s2m_travel_remote_cine()
{
    return g_travel && g_travel->remoteCine();
}
bool s2m_travel_local_cine()
{
    return g_travel && g_travel->localCine();
}
bool s2m_travel_cine_on()
{
    return g_travel && g_travel->cineOn();
}
bool s2m_travel_cine_camera()
{
    return g_travel && g_travel->cineCamera();
}
bool s2m_travel_cine_signal()
{
    return g_travel && g_travel->cineSignal();
}
bool s2m_travel_remote_cine_cam_view(int view)
{
    return g_travel && g_travel->remoteCineCameraView(view);
}
bool s2m_travel_remote_cine_cam()
{
    return g_travel && g_travel->remoteCineCamera();
}
bool s2m_travel_local_cine_cam()
{
    return g_travel && g_travel->localCineCamera();
}
bool s2m_travel_frozen()
{
    return g_travel && g_travel->frozen();
}
bool s2m_travel_god_held()
{
    return g_travel && g_travel->godHeld();
}
bool s2m_travel_tpf_busy()
{
    return g_travel && g_travel->tpf().job.has_value();
}
std::string s2m_travel_ft_lock()
{
    return g_travel ? g_travel->ftLockNow() : std::string();
}
void s2m_travel_suppress_ft(double secs)
{
    if (g_travel)
        g_travel->ftSuppress(secs);
}
void s2m_travel_shutdown()
{
    if (g_travel)
        g_travel->shutdown();
}
double s2m_travel_leash_m()
{
    return g_travel ? g_travel->leashM() : 350;
}
void s2m_travel_leash_check(const s2t::Remote &r, const s2t::Vec3 &p)
{
    if (g_travel)
        g_travel->leashCheck(r, p);
}
void s2m_travel_lr_set(const std::string &n, double m, double secs, const std::string &why, bool hard)
{
    if (g_travel)
        g_travel->lrSet(n, m, secs, why, hard);
}
void s2m_travel_lr_drop(const std::string &n, const std::string &why)
{
    if (g_travel)
        g_travel->lrDrop(n, why);
}
bool s2m_travel_lr_pull(const std::string &n, double m, double secs, const std::string &why)
{
    return g_travel && g_travel->lrPull(n, m, secs, why);
}
bool s2m_travel_pull_now(double x, double y, double z, std::optional<double> yaw, const std::string &why)
{
    return g_travel && g_travel->tpfNow(x, y, z, yaw, why);
}
void s2m_travel_mq_seen(const std::string &sid)
{
    if (g_travel)
        g_travel->mqSeen(sid);
}
bool s2m_travel_mq_sid(const std::string &sid)
{
    return g_travel ? g_travel->mqSid(sid) : true;
}
bool s2m_travel_is_main(const std::string &sid)
{
    return s2t::Travel::isMain(sid);
}
double s2m_travel_cj_before_start(const std::string &sid)
{
    return g_travel ? g_travel->cjBeforeStart(sid) : 0;
}
bool s2m_travel_cj_on_remote_cause(const std::string &sid)
{
    return g_travel && g_travel->cjOnRemoteCause(sid);
}
