#include "s2m_quest_internal.h"
#include "s2m_digest_logic.h"
#include "s2m_quest_kit_logic.h"
#include "s2m_quest_share_logic.h"
#include "s2m_gather_api.h"
#include "s2x_extern.h"

namespace s2m_quest
{
namespace detail
{
Env *E = nullptr;
Hooks g_hooks;
SceneBridge g_sb;
void (*g_io_urgent)(const char *) = nullptr;
void (*g_allow_radio)(const char *) = nullptr;

bool is_radio_dialog_sid(const std::string &sid)
{
    std::string low;
    low.reserve(sid.size());
    for (char c : sid)
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (low.find("cutscene") != std::string::npos)
        return false;
    return low.find("emission") != std::string::npos || low.find("_radio_") != std::string::npos ||
           low.find("radiocall") != std::string::npos || low.find("callplayer") != std::string::npos;
}

std::string asciiLower(std::string_view s)
{
    std::string low;
    low.reserve(s.size());
    for (char c : s)
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return low;
}

bool isSafeZoneSpawnSid(std::string_view sid)
{
    std::string low = asciiLower(sid);
    if (low.find("safezone") == std::string::npos)
        return false;
    size_t pos = 0;
    while ((pos = low.find("spawn", pos)) != std::string::npos)
    {
        if (pos < 2 || low.compare(pos - 2, 2, "de") != 0)
            return true;
        pos += 5;
    }
    return false;
}

bool isCutsceneSid(std::string_view sid)
{
    std::string low = asciiLower(sid);
    if (low.find("aftercutscene") != std::string::npos)
        return false;
    return low.find("cutscene") != std::string::npos;
}

std::string safeZoneQuestPrefix(std::string_view sid)
{
    std::string low = asciiLower(sid);
    size_t pos = low.find("_spawn");
    if (pos != std::string::npos && pos > 0)
        return std::string(sid.substr(0, pos));
    return {};
}

std::string num(double v)
{
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15)
        return fmt("%lld", static_cast<long long>(v));
    return fmt("%.14g", v);
}

const char *tf(bool b)
{
    return b ? "true" : "false";
}

using nola::lf_q;

std::string lf_info(const std::string &e)
{
    if (e.empty())
        return {};
    size_t sp = e.find(' ');
    size_t eq = e.find('=');
    if (eq != std::string::npos && (sp == std::string::npos || eq < sp))
    {
        // Rename trigger-object pid= to obj_pid= so it never collides with peer pid= from vwho().
        std::string out = " " + e;
        size_t pos = 0;
        while ((pos = out.find(" pid=", pos)) != std::string::npos)
        {
            out.replace(pos, 5, " obj_pid=");
            pos += 9;
        }
        return out;
    }
    return " detail=" + lf_q(e);
}

bool lspace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}
bool ldigit(char c)
{
    return c >= '0' && c <= '9';
}
bool lalnum(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

bool tonum(std::string_view s, double &out)
{
    size_t a = 0, b = s.size();
    while (a < b && lspace(s[a]))
        ++a;
    while (b > a && lspace(s[b - 1]))
        --b;
    if (a == b)
        return false;
    std::string t(s.substr(a, b - a));
    for (char c : t)
        if (c == 'i' || c == 'I' || c == 'n' || c == 'N')
            return false;
    char *end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    if (!end || *end != '\0')
        return false;
    out = v;
    return true;
}

bool all_digits(std::string_view s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!ldigit(c))
            return false;
    return true;
}

std::vector<std::string> words(std::string_view s)
{
    std::vector<std::string> r;
    size_t i = 0;
    while (i < s.size())
    {
        while (i < s.size() && lspace(s[i]))
            ++i;
        size_t j = i;
        while (j < s.size() && !lspace(s[j]))
            ++j;
        if (j > i)
            r.emplace_back(s.substr(i, j - i));
        i = j;
    }
    return r;
}

std::vector<std::string> gm(std::string_view s, char sep)
{
    std::vector<std::string> r;
    size_t i = 0;
    while (i < s.size())
    {
        size_t j = s.find(sep, i);
        if (j == std::string_view::npos)
            j = s.size();
        if (j > i)
            r.emplace_back(s.substr(i, j - i));
        i = j + 1;
    }
    return r;
}

std::vector<std::string> split_keep(std::string_view s, char sep)
{
    std::vector<std::string> r;
    size_t i = 0;
    for (;;)
    {
        size_t j = s.find(sep, i);
        if (j == std::string_view::npos)
        {
            r.emplace_back(s.substr(i));
            break;
        }
        r.emplace_back(s.substr(i, j - i));
        i = j + 1;
    }
    return r;
}

std::vector<std::string> lines(std::string_view s)
{
    std::vector<std::string> r;
    size_t i = 0;
    while (i < s.size())
    {
        size_t j = s.find('\n', i);
        if (j == std::string_view::npos)
            j = s.size();
        std::string ln(s.substr(i, j - i));
        if (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        r.push_back(std::move(ln));
        i = j + 1;
    }
    return r;
}

std::string join(const std::vector<std::string> &v, const char *sep)
{
    std::string r;
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (i)
            r += sep;
        r += v[i];
    }
    return r;
}

bool starts(std::string_view s, std::string_view p)
{
    return s.size() >= p.size() && s.substr(0, p.size()) == p;
}

bool parse3(std::string_view e, std::string &seq, std::string &mid, std::string &n)
{
    size_t c1 = e.find(',');
    if (c1 == std::string_view::npos)
        return false;
    size_t c2 = e.find(',', c1 + 1);
    if (c2 == std::string_view::npos)
        return false;
    if (e.find(',', c2 + 1) != std::string_view::npos)
        return false;
    std::string_view a = e.substr(0, c1), b = e.substr(c1 + 1, c2 - c1 - 1), c = e.substr(c2 + 1);
    if (!all_digits(a) || b.empty() || !all_digits(c))
        return false;
    seq = std::string(a);
    mid = std::string(b);
    n = std::string(c);
    return true;
}

double fl(const char *k, double d)
{
    return E->fl(k, d);
}
bool on(const char *k, double d)
{
    return E->fl(k, d) == 1;
}
bool host()
{
    return E->host();
}
double now()
{
    return E->now();
}
void log(const std::string &s)
{
    E->log(s);
}
void log(nola::LogLevel lvl, const std::string &s)
{
    E->log(lvl, s);
}
std::string part(const char *tag)
{
    std::string s;
    if (!E->part(tag, s))
        return {};
    return s;
}
bool has_part(const char *tag, std::string &out)
{
    return E->part(tag, out);
}
int nv()
{
    if (!host() || !on("mcquest", 1))
        return 1;
    return std::max(1, std::min(4, E->nviews()));
}
bool has_partv(int v, const char *tag, std::string &out)
{
    return v == 0 ? E->part(tag, out) : E->part_v(v, tag, out);
}
std::string partv(int v, const char *tag)
{
    std::string s;
    if (!has_partv(v, tag, s))
        return {};
    return s;
}
std::string vpfx(int v)
{
    return nv() > 1 ? std::to_string(E->view_pid(v)) + ":" : std::string();
}
std::string vwho(int v)
{
    return nv() > 1 ? " pid=" + std::to_string(E->view_pid(v)) : std::string();
}

std::string d1_unesc(std::string_view s)
{
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            char c = s[i + 1];
            if (c == '\\')
            {
                r += '\\';
                ++i;
                continue;
            }
            if (c == 't')
            {
                r += '\t';
                ++i;
                continue;
            }
            if (c == 'r')
            {
                r += '\r';
                ++i;
                continue;
            }
            if (c == 'n')
            {
                r += '\n';
                ++i;
                continue;
            }
        }
        r += s[i];
    }
    return r;
}

bool d1_parse(std::string_view text, std::vector<D1Row> &rows, std::string &err)
{
    auto ls = lines(text);
    if (ls.empty())
    {
        err = "empty";
        return false;
    }
    auto head = split_keep(ls[0], '\t');
    if (head.size() < 3 || head[head.size() - 2] != "t" || head.back() != "v")
    {
        err = "bad_header";
        return false;
    }
    size_t depth = head.size() - 2;
    for (size_t li = 1; li < ls.size(); ++li)
    {
        if (ls[li].empty())
            continue;
        auto c = split_keep(ls[li], '\t');
        if (c.size() != depth + 2)
        {
            err = fmt("bad_line_%zu", li + 1);
            return false;
        }
        D1Row r;
        for (size_t k = 0; k < depth; ++k)
        {
            if (c[k].empty())
                break;
            r.key.push_back(d1_unesc(std::string_view(c[k]).substr(1)));
        }
        r.t = c[depth].empty() ? 's' : c[depth][0];
        r.v = d1_unesc(c[depth + 1]);
        rows.push_back(std::move(r));
    }
    return true;
}

int g_qitLoaded = 0;
QiTab g_qit;
s2m_quest_kit::Gear g_gear;
bool g_gearLoaded = false;

// True for the player's base kit and for weapons and equipment: the quest-item mirror never copies or removes them.
bool qiNotQuest(const std::string &sid)
{
    if (!g_gearLoaded)
    {
        g_gearLoaded = true;
        std::string text;
        if (E->data("s2u_equip.tsv", text))
            g_gear.load(text);
        else
            log(nola::LogLevel::Warn, "quest.qitem_gear ok=0 file=s2u_equip.tsv why=missing kit_only=1");
    }
    return g_gear.not_quest(sid);
}

QiTab *qiTab()
{
    if (g_qitLoaded != 0)
        return g_qitLoaded > 0 ? &g_qit : nullptr;
    g_qitLoaded = -1;
    std::string text, err;
    std::vector<D1Row> rows;
    if (!E->data("s2u_qitems.tsv", text))
        err = "not_found";
    else if (!d1_parse(text, rows, err))
    {
    }
    if (!err.empty())
    {
        log(nola::LogLevel::Warn, "quest.qitem_load ok=0 file=s2u_qitems.tsv err=" + lf_q(err));
        return nullptr;
    }
    QiTab T;
    std::map<long long, QiTab::Pos> pos;
    bool hasS = false;
    for (auto &r : rows)
    {
        if (r.key.size() >= 2 && r.key[0] == "S")
        {
            double v = 0;
            tonum(r.v, v);
            if (!qiNotQuest(r.key[1]))
                T.set_S(r.key[1], static_cast<int>(v));
            else
                log("quest.qitem_load act=skip why=base_kit sid=" + lf_q(r.key[1]));
            hasS = true;
        }
        else if (r.key.size() >= 2 && r.key[0] == "norm")
            T.norm.insert(r.key[1]);
        else if (r.key.size() >= 2 && r.key[0] == "skip")
        {
            double v = 0;
            tonum(r.v, v);
            T.skip[r.key[1]] = v;
        }
        else if (r.key.size() >= 3 && r.key[0] == "pos")
        {
            long long i = std::atoll(r.key[1].c_str());
            long long f = std::atoll(r.key[2].c_str());
            auto &p = pos[i];
            double v = 0;
            if (f == 1 && tonum(r.v, v))
                p.x = v;
            else if (f == 2 && tonum(r.v, v))
                p.y = v;
            else if (f == 3 && tonum(r.v, v))
                p.z = v;
            else if (f == 4)
                p.guid = r.v;
            else if (f == 5)
                p.type = r.v;
            else if (f == 6)
                p.sids = r.v;
        }
    }
    if (!hasS)
    {
        log(nola::LogLevel::Warn, "quest.qitem_load ok=0 file=s2u_qitems.tsv err=missing_S");
        return nullptr;
    }
    for (long long i = 1; pos.count(i); ++i)
        T.pos.push_back(pos[i]);
    for (auto &[s, n] : T.S)
        T.list.push_back(s);
    g_qit = std::move(T);
    g_qitLoaded = 1;
    log(fmt("quest.qitem_load ok=1 items=%d skip=%d pos=%d", static_cast<int>(g_qit.list.size()),
            static_cast<int>(g_qit.skip.size()), static_cast<int>(g_qit.pos.size())));
    return &g_qit;
}

int qiCount(Id obj, const std::string &sid)
{
    if (!obj)
        return 0;
    return E->count(obj, sid);
}

State S;
std::optional<double> g_qlogBase;
std::optional<std::string> g_qdropKey;
uint64_t g_qdEpoch = 0;

s2m_save::QState &SQ()
{
    return E->sq();
}

Trig &trigSt()
{
    if (!S.trig)
    {
        S.trig.emplace();
    }
    return *S.trig;
}

bool isDist(const std::string &sid)
{
    return sid.size() > 9 && sid.compare(sid.size() - 9, 9, "_CondDist") == 0;
}

bool isExitTriggerSid(std::string_view sid)
{
    return sid.find("OnTriggerExit") != std::string_view::npos;
}

// Emission warnings are per-player notifications: only the peer whose pawn walks into the box sees the
// line, so a client-only sighting is not a quest divergence. Excluded from the qdiv report while the
// ordinary trigger relay still hands the node to the host when it does fire.
bool isLocalNotifyTrigger(std::string_view sid)
{
    return sid.find("EmissionWarning") != std::string_view::npos;
}

bool isHubAutoDoorQuest(std::string_view q)
{
    return q == "Skadovsk_Radio" || q == "Shevchenko_Radio" || q == "NoonBase_Radio" || q == "RookieVillage_DoorOpener";
}

bool isHubAutoDoorTriggerSid(std::string_view sid)
{
    return starts(sid, "Skadovsk_Radio_") || starts(sid, "Shevchenko_Radio_") || starts(sid, "NoonBase_Radio_") ||
           starts(sid, "RookieVillage_DoorOpener_") || sid == "NoonBase_Hub_Trigger_Player_29408" ||
           sid == "NoonBase_Hub_Trigger_Player_1";
}

bool isHubAutoDoorNodeSid(std::string_view sid)
{
    if (sid.find("Lock") != std::string_view::npos || sid.find("Unlock") != std::string_view::npos ||
        sid.find("Force") != std::string_view::npos)
        return false;
    if (starts(sid, "ConcretePlant_Hub_SendSignal_BP_DoorView"))
        return sid.find("OpenDoorReceiver") != std::string_view::npos ||
               sid.find("CloseDoorReceiver") != std::string_view::npos;
    if (starts(sid, "RookieVillage_Hub_SendSignal_BP_BunkerDoor_06.ReceiverOff"))
        return true;
    const std::string_view base = sid.substr(0, sid.find('.'));
    if (base == "IKARCamp_Hub_SendSignal_10" || base == "IKARCamp_Hub_SendSignal_11" ||
        base == "IKARCamp_Hub_SendSignal_12" || base == "IKARCamp_Hub_SendSignal_13" ||
        base == "IKARCamp_Hub_SendSignal_25" || base == "IKARCamp_Hub_SendSignal_28" ||
        base == "IKARCamp_Hub_SendSignal_4" || base == "Zalesie_Hub_SendSignal" || base == "Zalesie_Hub_SendSignal_1" ||
        base == "Zalesie_Hub_SendSignal_2" || base == "Zalesie_Hub_SendSignal_3" ||
        base == "Zalesie_Hub_SendSignal_4" || base == "Zalesie_Hub_SendSignal_5" || base == "Zalesie_Hub_SendSignal_6")
        return true;
    if (sid.find("CloseDoorReceiver") != std::string_view::npos)
    {
        static constexpr std::string_view kHubClosePrefixes[] = {
            "RookieVillage_Hub_SendSignal_BP_DoorView",
            "IKARCamp_Hub_SendSignal_BP_DoorView",
            "NoonBase_Hub_",
            "Rostok_Radio_",
            "Rostok_Hub_",
            "Yanov_Hub_",
            "Terricon_Hub_",
            "DKEnergetic_Hub_",
            "Himzavod_Hub_",
            "ConcretePlant_Hub_",
            "Shevchenko_Hub_",
        };
        for (std::string_view p : kHubClosePrefixes)
        {
            if (starts(sid, p))
                return true;
        }
    }
    // Proximity autodoor receivers use the _hub_door_<n> suffix in every hub; their quest-graph
    // SendSignal must stay local so each peer's own trigger box drives the door. Story bunker doors do
    // not carry that suffix, and hub_door_4 is the quest-locked Skadovsk interior door that must relay.
    if (sid.find("SendSignal") != std::string_view::npos && sid.find("_hub_door_") != std::string_view::npos &&
        sid.find("_hub_door_4") == std::string_view::npos)
        return true;
    if (sid.find("BunkerDoor") == std::string_view::npos)
        return false;
    if (starts(sid, "Skadovsk_Radio_SendSignal_"))
        return sid.find("hub_door_4") == std::string_view::npos;
    return starts(sid, "Shevchenko_Radio_SendSignal_") || starts(sid, "NoonBase_Radio_SendSignal_") ||
           starts(sid, "RookieVillage_DoorOpener_SendSignal_") ||
           starts(sid, "NoonBase_Hub_SendSignal_Lodochka_BunkerDoor_06");
}

void trigLoad(std::vector<TrigRow> &rows)
{
    std::string text;
    if (E->data("s2u_triggers.tsv", text))
    {
        for (auto &ln : lines(text))
        {
            auto c = split_keep(ln, '\t');
            double x, y, z;
            if (c.size() >= 5 && tonum(c[2], x) && tonum(c[3], y) && tonum(c[4], z))
            {
                const bool dist = isDist(c[0]);
                const bool cond = dist || c[0].find("_CondTrigger") != std::string::npos;
                if ((!cond && isExitTriggerSid(c[0])) || isHubAutoDoorQuest(c[1]) || isHubAutoDoorTriggerSid(c[0]))
                    continue;
                TrigRow r;
                r.sid = c[0];
                r.q = c[1];
                r.x = x;
                r.y = y;
                r.z = z;
                double v;
                r.yaw = c.size() >= 6 && tonum(c[5], v) ? v : 0;
                r.sx = c.size() >= 7 && tonum(c[6], v) ? v : 100;
                r.sy = c.size() >= 8 && tonum(c[7], v) ? v : 100;
                r.sz = c.size() >= 9 && tonum(c[8], v) ? v : 100;
                r.shape = c.size() >= 10 ? c[9] : std::string("Box");
                if (c.size() >= 11 && c[10].size() == 32)
                    r.guid = c[10];
                r.dist = dist;
                r.cond = cond;
                r.bound = r.dist ? std::fabs(r.sx) : (r.shape == "Box" ? std::hypot(r.sx, r.sy) : std::fabs(r.sx));
                rows.push_back(std::move(r));
            }
        }
    }
    log("quest.trig_load ok=1 count=" + std::to_string(rows.size()) + " file=s2u_triggers.tsv");
}

void trigBuildIndex(Trig &T)
{
    T.bySid.clear();
    T.bySid.reserve(T.rows.size());
    T.normRows.clear();
    T.condRows.clear();
    for (size_t i = 0; i < T.rows.size(); ++i)
    {
        T.bySid.emplace(T.rows[i].sid, i);
        if (T.rows[i].cond || T.rows[i].dist)
            T.condRows.push_back(i);
        else
            T.normRows.push_back(i);
    }
    T.insideIdx.assign(T.rows.size(), 0);
    T.condPres.clear();
    T.indexBuilt = true;
}

std::vector<TrigRow> &trigRows(Trig &T)
{
    if (!T.rowsLoaded)
    {
        T.rowsLoaded = true;
        trigLoad(T.rows);
        trigBuildIndex(T);
    }
    else if (!T.indexBuilt)
    {
        trigBuildIndex(T);
    }
    return T.rows;
}

bool trigInside(const TrigRow &r, const V3 &q, double m)
{
    double dx = q.x - r.x, dy = q.y - r.y, dz = q.z - r.z;
    if (r.dist)
        return dx * dx + dy * dy + dz * dz <= r.sx * r.sx;
    if (r.shape != "Box")
        return dx * dx + dy * dy < (r.sx + m) * (r.sx + m) && std::fabs(dz) < r.sz + m + 100;
    double a = -(r.yaw * 3.14159265358979323846 / 180.0);
    double c = std::cos(a), s = std::sin(a);
    double lx = dx * c - dy * s, ly = dx * s + dy * c;
    return std::fabs(lx) <= r.sx + m && std::fabs(ly) <= r.sy + m && std::fabs(dz) <= r.sz + m + 100;
}

bool trSelf(Trig &T, const std::string &sid, const std::string &seq, double t)
{
    if (fl("trigself", 0) != 1 || fl("lead", 0) != 1)
        return false;
    auto it = T.sent.find(sid);
    if (it == T.sent.end() || t - it->second > fl("trigre", 30))
        return false;
    double at = it->second;
    // The host already ran this trigger itself. Stamp the coverage window now so a client
    // report of the same trigger (whose step timestamp can predate the host's own entry by
    // more than trigre during a held elevator/loader) is never read as a divergence.
    T.fired[sid] = t;
    auto sl = T.selfLog.find(sid);
    if (sl == T.selfLog.end() || sl->second != at)
    {
        T.selfLog[sid] = at;
        log(fmt("quest.qn_skip why=host_entered sid=%s seq=%s age_s=%.1f", sid.c_str(), seq.c_str(), t - at));
    }
    return true;
}

bool trLate(Trig &T, const std::string &sid, double t)
{
    if (fl("trigself", 0) != 1 || fl("lead", 0) != 1 || !host())
        return false;
    auto it = T.fired.find(sid);
    if (it == T.fired.end() || t - it->second > fl("trigre", 30))
        return false;
    log(fmt("quest.trig_late sid=%s age_s=%.1f", sid.c_str(), t - it->second));
    return true;
}

const TrigRow *condRow(Trig &T, std::string_view sid)
{
    auto &rows = trigRows(T);
    auto it = T.bySid.find(sid);
    if (it != T.bySid.end() && rows[it->second].cond)
        return &rows[it->second];
    return nullptr;
}

void condHold(const std::string &sid, CondIn &c)
{
    std::string e;
    int r = E->trig_enter(c.guid, 1, e);
    if (r == c.rc)
        return;
    c.rc = r;
    log(fmt("quest.qcond act=hold rc=%s sid=%s guid=%s%s", trig_rc_name(r), sid.c_str(), c.guid.c_str(),
            lf_info(e).c_str()));
}

void condRelease(const std::string &sid, CondIn &c, const char *why)
{
    std::string e;
    int r = E->trig_enter(c.guid, 2, e);
    log(fmt("quest.qcond act=release rc=%s why=%s sid=%s guid=%s%s", trig_rc_name(r), why, sid.c_str(), c.guid.c_str(),
            lf_info(e).c_str()));
}

void condSyncHold(const Trig &T)
{
    std::set<std::string> gs;
    for (const auto &kv : T.condIn)
        if (!kv.second.views.empty() && !kv.second.guid.empty())
            gs.insert(kv.second.guid);
    E->trig_hold_set(gs);
}

void condEnter(Trig &T, int v, const std::string &sid)
{
    const TrigRow *row = condRow(T, sid);
    if (!row || row->guid.empty())
        return;
    CondIn &c = T.condIn[sid];
    c.guid = row->guid;
    if (c.views.empty())
        c.rc = kTrigUnset;
    if (!c.views.insert(v).second)
        return;
    log(fmt("quest.qcond act=enter sid=%s%s in=%d", sid.c_str(), vwho(v).c_str(), static_cast<int>(c.views.size())));
    condSyncHold(T);
    condHold(sid, c);
}

void condLeave(Trig &T, int v, const std::string &sid)
{
    auto it = T.condIn.find(sid);
    if (it == T.condIn.end() || !it->second.views.erase(v))
        return;
    log(fmt("quest.qcond act=leave sid=%s%s in=%d", sid.c_str(), vwho(v).c_str(),
            static_cast<int>(it->second.views.size())));
    if (it->second.views.empty())
    {
        CondIn c = it->second;
        T.condIn.erase(it);
        condSyncHold(T);
        condRelease(sid, c, "client_left");
    }
}

void condTick(Trig &T, double t, int NV)
{
    if (T.condIn.empty())
        return;
    const bool live = fl("qcondtrig", 1) == 1;
    if (live && t - T.condAt < 0.5)
        return;
    T.condAt = t;
    bool changed = false;
    for (auto it = T.condIn.begin(); it != T.condIn.end();)
    {
        CondIn &c = it->second;
        for (auto v = c.views.begin(); v != c.views.end();)
        {
            const bool up = *v < NV && (*v == 0 ? E->peer_state() == 1 : E->peer_state_v(*v) == 1);
            if (live && up)
            {
                ++v;
                continue;
            }
            log(fmt("quest.qcond act=drop why=%s sid=%s%s in=%d", live ? "peer_down" : "flag_off", it->first.c_str(),
                    vwho(*v).c_str(), static_cast<int>(c.views.size()) - 1));
            if (*v >= 0 && *v < 4)
                T.qncRaw[*v].clear();
            v = c.views.erase(v);
        }
        if (c.views.empty())
        {
            std::string k = it->first;
            CondIn rel = c;
            it = T.condIn.erase(it);
            changed = true;
            condSyncHold(T);
            condRelease(k, rel, live ? "peer_down" : "flag_off");
            continue;
        }
        condHold(it->first, c);
        ++it;
    }
    if (changed)
        condSyncHold(T);
}

int g_evLoaded = 0;
std::map<std::string, EvRow> g_ev;
bool g_cuApply = false;

bool copyKind(const std::string &k)
{
    return k == "R" || k == "V" || k == "H";
}

std::map<std::string, EvRow> *evTab()
{
    if (g_evLoaded != 0)
        return g_evLoaded > 0 ? &g_ev : nullptr;
    g_evLoaded = -1;
    std::string text, err;
    std::vector<D1Row> rows;
    if (!E->data("s2u_qevent.tsv", text))
        err = "not_found";
    else if (!d1_parse(text, rows, err))
    {
    }
    if (!err.empty())
    {
        log(nola::LogLevel::Warn, "quest.qev_load ok=0 file=s2u_qevent.tsv err=" + lf_q(err));
        return nullptr;
    }
    for (auto &r : rows)
    {
        if (r.key.size() < 2 || r.key[0] != "ev")
            continue;
        auto w = words(r.v);
        if (w.size() < 3)
            continue;
        g_ev[r.key[1]] = {w[0], w[1], w[2] == "1"};
    }
    g_evLoaded = 1;
    log(fmt("quest.qev_load ok=1 count=%d file=s2u_qevent.tsv", static_cast<int>(g_ev.size())));
    return &g_ev;
}

const EvRow *evRow(const std::string &sid)
{
    if (fl("qevent", 0) != 1)
        return nullptr;
    auto *tab = evTab();
    if (!tab)
        return nullptr;
    auto it = tab->find(sid);
    return it == tab->end() ? nullptr : &it->second;
}

bool haStale(const std::string &sid, int n);
bool haKnown(const std::string &sid);
int haCount(const std::string &sid);
int haRelayN(const std::string &sid);
bool haEchoEnd(const std::string &sid, double t);
void haZ(const std::string &sid);

double evReWindow(std::string_view sid)
{
    return sid == "MistAnomalyQuest_OnSignalReceived" ? 2.5 : fl("trigre", 30);
}

bool evEcho(Trig &T, const std::string &sid, const std::string &seq, double t)
{
    const EvRow *r = evRow(sid);
    if (!r)
        return false;
    auto h = T.hfire.find(sid);
    if (h == T.hfire.end())
        return false;
    if (r->rep && t - h->second > evReWindow(sid))
        return false;
    log(fmt("quest.qev_skip why=host_fired sid=%s seq=%s age_s=%.1f", sid.c_str(), seq.c_str(), t - h->second));
    return true;
}

// Quest event kinds that a vault.restore re-materialises (carried items, money, modded attachments). Only
// these are suppressed while a restore is applying — every other kind (radio signals, dialogs, ...) keeps flowing.

bool aaCall(const char *fn, const std::string &sid, std::string &e)
{
    int r = E->aa(fn, sid, e);
    if (r == mgr_missing)
    {
        e = "no_aa_mgr";
        return false;
    }
    return r == call_ok;
}

std::string distNode(const std::string &sid)
{
    return sid.substr(0, sid.size() - 9);
}

void distFire(const std::string &sid, DistIn &d, double t)
{
    d.last = t;
    if (fl("qdisthold", 1) == 1 && E->world_held())
    {
        if (d.rc == kTrigNoUnit)
            return;
        d.rc = kTrigNoUnit;
        log(nola::LogLevel::Debug, fmt("quest.qdist act=defer why=world_held node=%s", distNode(sid).c_str()));
        return;
    }
    std::string e;
    const bool ok = aaCall("XEndQuestNodeBySID", distNode(sid), e);
    const int r = ok ? 1 : 0;
    if (r == d.rc)
        return;
    d.rc = r;
    log(nola::LogLevel::Debug, fmt("quest.qdist act=end ok=%d node=%s%s", ok ? 1 : 0, distNode(sid).c_str(),
                                   ok ? "" : (" err=" + lf_q(e)).c_str()));
}

void distEnter(Trig &T, int v, const std::string &sid)
{
    DistIn &d = T.distIn[sid];
    const bool first = d.views.empty();
    if (!d.views.insert(v).second)
        return;
    if (first)
        d.rc = kTrigUnset;
    double rad = 0;
    auto &rows = trigRows(T);
    auto rit = T.bySid.find(sid);
    if (rit != T.bySid.end() && rows[rit->second].dist)
        rad = rows[rit->second].sx;
    log(nola::LogLevel::Debug, fmt("quest.qdist act=enter node=%s%s rad_cm=%.0f in=%d", distNode(sid).c_str(),
                                   vwho(v).c_str(), rad, static_cast<int>(d.views.size())));
    distFire(sid, d, now());
}

void distLeave(Trig &T, int v, const std::string &sid)
{
    auto it = T.distIn.find(sid);
    if (it == T.distIn.end() || !it->second.views.erase(v))
        return;
    log(nola::LogLevel::Debug, fmt("quest.qdist act=leave node=%s%s in=%d", distNode(sid).c_str(), vwho(v).c_str(),
                                   static_cast<int>(it->second.views.size())));
    if (it->second.views.empty())
        T.distIn.erase(it);
}

void distTick(Trig &T, double t, int NV)
{
    if (T.distIn.empty())
        return;
    const bool live = fl("qdist", 1) == 1;
    if (live && t - T.distAt < 0.5)
        return;
    T.distAt = t;
    for (auto it = T.distIn.begin(); it != T.distIn.end();)
    {
        DistIn &d = it->second;
        for (auto v = d.views.begin(); v != d.views.end();)
        {
            const bool up = *v < NV && (*v == 0 ? E->peer_state() == 1 : E->peer_state_v(*v) == 1);
            if (live && up)
            {
                ++v;
                continue;
            }
            log(nola::LogLevel::Debug,
                fmt("quest.qdist act=drop why=%s node=%s%s in=%d", live ? "peer_down" : "flag_off",
                    distNode(it->first).c_str(), vwho(*v).c_str(), static_cast<int>(d.views.size()) - 1));
            if (*v >= 0 && *v < 4)
                T.qncRaw[*v].clear();
            v = d.views.erase(v);
        }
        if (d.views.empty())
        {
            it = T.distIn.erase(it);
            continue;
        }
        if (t - d.last >= fl("qdistre", 2))
            distFire(it->first, d, t);
        ++it;
    }
}

bool trigRetryable(int r)
{
    return r == kTrigNoUnit || r == kTrigWrongUnit || r == kTrigNoMgr || r == kTrigNotLoaded;
}

void trigQueued(Trig &T, const TrigPend &p, double t, const std::string &how)
{
    std::string qid = p.qid;
    if (qid.empty())
    {
        size_t q = p.sid.find("_On");
        if (q == std::string::npos)
            q = p.sid.find("_Trigger");
        if (q != std::string::npos && q > 0)
            qid = p.sid.substr(0, q);
    }
    bool queued = false;
    if (!qid.empty())
    {
        queued = true;
        bool dup = false;
        for (auto &x : T.rt)
            if (x.sid == p.sid)
                dup = true;
        if (!dup)
            T.rt.push_back({p.sid, qid, p.who, how, t, p.qn0, p.n0});
    }
    if (!queued && fl("qhact", 1) == 1 && haKnown(p.sid) && !(fl("qrearm", 1) == 1 && haCount(p.sid) != p.n0))
        haZ(p.sid);
}

// A trigger the host has not streamed stays pending until it loads (or the TTL passes) instead of being
// dropped after a few tries: the guest can be far from the host player, so the volume may never load
// while they are apart. The check is one trigger lookup per pending entry every kPendGap seconds.
constexpr double kPendTtl = 600.0;
constexpr double kPendGap = 2.0;
constexpr size_t kMaxPend = 32;
constexpr double kPendLeftCm = 5000.0;

void trigPendTick(Trig &T, double t)
{
    if (T.pend.empty())
        return;
    const int maxTries = static_cast<int>(std::max(1.0, fl("qntries", 3)));
    const double gap = std::max(0.1, fl("qnretrygap", 1));
    for (size_t i = 0; i < T.pend.size();)
    {
        TrigPend &p = T.pend[i];
        if (p.sess >= 0 && p.view >= 0 && E->peer_sessions_v(p.view) != p.sess)
        {
            log(fmt("quest.qn_retry act=clear why=session_changed sid=%s seq=%s%s", p.sid.c_str(), p.seq.c_str(),
                    p.who.c_str()));
            if (p.held)
                log(fmt("quest.qn_pend act=expire why=session sid=%s age_s=%.1f", p.sid.c_str(), t - p.t0));
            T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (t < p.next)
        {
            ++i;
            continue;
        }
        std::string posNote;
        if (p.held)
        {
            // A guest that has walked away since reporting no longer stands in the volume: do not enter it for them.
            V3 cur;
            if (p.hasAt && E->view_pos(p.view, cur))
            {
                const double dx = cur.x - p.at.x, dy = cur.y - p.at.y;
                const double d = std::sqrt(dx * dx + dy * dy);
                if (d > kPendLeftCm)
                {
                    log(fmt("quest.qn_pend act=expire why=left sid=%s age_s=%.1f dist_cm=%.0f", p.sid.c_str(), t - p.t0,
                            d));
                    T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
                posNote = fmt(" pos=ok dist_cm=%.0f", d);
            }
            else
                posNote = " pos=unk";
        }
        std::string e;
        int tr = E->trig_enter(p.guid, 0, e);
        if (tr >= 0)
        {
            if (p.held)
            {
                log(fmt("quest.qn_pend act=fire rc=%s sid=%s age_s=%.1f%s", trig_rc_name(tr), p.sid.c_str(), t - p.t0,
                        posNote.c_str()));
                // The verdict window and the listener baseline start at the fire, not at the original report.
                p.qn0 = S.qs.log.size();
                p.n0 = fl("qhact", 1) == 1 ? haCount(p.sid) : -1;
            }
            log(fmt("quest.qn_retry ok=1 rc=%s sid=%s seq=%s%s", trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(),
                    p.who.c_str()));
            if (tr == kTrigOk && on("cjoin", 0) && E->mq_sid(p.sid))
                E->cj_cause(p.sid);
            trigQueued(T, p, t, "TriggerManager");
            T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (p.held && trigRetryable(tr))
        {
            if (t - p.t0 >= kPendTtl)
            {
                log(fmt("quest.qn_pend act=expire why=ttl rc=%s sid=%s age_s=%.1f", trig_rc_name(tr), p.sid.c_str(),
                        t - p.t0));
                T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            p.tr = tr;
            p.next = t + kPendGap;
            ++i;
            continue;
        }
        if (tr == kTrigNotLoaded)
        {
            p.held = true;
            p.tr = tr;
            p.next = t + kPendGap;
            log(fmt("quest.qn_pend act=add rc=%s sid=%s seq=%s%s age_s=%.1f", trig_rc_name(tr), p.sid.c_str(),
                    p.seq.c_str(), p.who.c_str(), t - p.t0));
            ++i;
            continue;
        }
        if (trigRetryable(tr) && p.tries + 1 < maxTries)
        {
            p.tries += 1;
            p.tr = tr;
            p.next = t + gap;
            log(fmt("quest.qn_retry ok=0 act=retry rc=%s sid=%s seq=%s%s next_try=%d max=%d wait_s=%.1f",
                    trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.who.c_str(), p.tries + 1, maxTries, gap));
            ++i;
            continue;
        }
        if (trigRetryable(tr))
        {
            // A trigger that never entered the host TriggerManager has no
            // graph node to end here: p.sid is the trigger event, not a quest
            // node. The old XEndQuestNodeBySID fallback reported ok=true while
            // the host graph did not advance, and could end a listener for a
            // step that never ran (double progression/lost progression).
            // Leave the graph untouched and let the client copy/recovery own
            // the presentation; the receipt stays deduped so it cannot loop.
            log(tr == kTrigNotLoaded ? nola::LogLevel::Info : nola::LogLevel::Warn,
                fmt("quest.qn_retry ok=0 act=giveup rc=%s sid=%s seq=%s%s tries=%d", trig_rc_name(tr), p.sid.c_str(),
                    p.seq.c_str(), p.who.c_str(), p.tries + 1));
            nola::diag::note("B2|trig|" + p.sid, "retry-giveup-" + std::to_string(tr), t, [&] {
                return fmt("quest.qn_retry ok=0 act=giveup rc=%s sid=%s seq=%s view=%d", trig_rc_name(tr),
                           p.sid.c_str(), p.seq.c_str(), p.view);
            });
        }
        else
        {
            log(nola::LogLevel::Warn, fmt("quest.qn_retry ok=0 act=drop rc=%s sid=%s seq=%s%s", trig_rc_name(tr),
                                          p.sid.c_str(), p.seq.c_str(), p.who.c_str()));
            nola::diag::note("B2|trig|" + p.sid, "retry-terminal-" + std::to_string(tr), t, [&] {
                return fmt("quest.qn_retry ok=0 act=drop rc=%s sid=%s seq=%s view=%d", trig_rc_name(tr), p.sid.c_str(),
                           p.seq.c_str(), p.view);
            });
        }
        T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

const s2m_quest_pickup::Table &qpickTab()
{
    if (S.qpickLoaded == 0)
    {
        S.qpickLoaded = 1;
        std::string text;
        if (E->data("s2u_qpick.tsv", text))
            log(fmt("quest.qpick_load ok=1 rows=%d file=s2u_qpick.tsv", s2m_quest_pickup::parse(text, S.qpick)));
        else
            log(nola::LogLevel::Warn, "quest.qpick_load ok=0 why=missing file=s2u_qpick.tsv");
    }
    return S.qpick;
}

// True on the host for an item the host has to collect itself: no copy of a guest's pickup is granted.
bool qnHostOwns(const std::string &sid)
{
    return host() && fl("qhostpick", 1) == 1 && s2m_quest_pickup::native_inv(qpickTab(), sid);
}

bool qnIsPickup(const std::string &sid)
{
    const EvRow *event = evRow(sid);
    return event && event->type == "OnPlayerGetItem";
}

// The item (and how many of it) the pickup node waits for in the host's inventory; empty when unknown.
std::pair<std::string, int> qnPickupItem(const std::string &sid)
{
    if (const s2m_quest_pickup::Listen *l = s2m_quest_pickup::listen(qpickTab(), sid))
        return {l->item, l->count};
    if (!S.qc)
        S.qc.emplace();
    if (qcTab(*S.qc))
        for (const auto &kv : S.qc->tab)
        {
            auto it = kv.second.item.find(sid);
            if (it != kv.second.item.end())
                return it->second;
        }
    return {};
}

// A pickup the host must make itself: a `listen` row of s2u_qpick.tsv, or a node waiting for a `native` item.
// Only these may stay unfired when the host never gets the item; any other pickup fires as before.
bool qnPickupListed(const std::string &sid)
{
    if (s2m_quest_pickup::listen(qpickTab(), sid))
        return true;
    const auto [item, count] = qnPickupItem(sid);
    return !item.empty() && s2m_quest_pickup::native_inv(qpickTab(), item);
}

// A listed pickup node whose item the host has not collected yet: ending it or re-syncing it would advance the
// host's quest without the item.
bool qnPickupLacksItem(const std::string &sid)
{
    if (fl("qhostpick", 1) != 1 || !qnIsPickup(sid) || !qnPickupListed(sid))
        return false;
    const auto [item, count] = qnPickupItem(sid);
    if (count <= 0)
        return false;
    const Id pawn = E->pawn();
    return !pawn || qiCount(pawn, item) < count;
}

void qnFire(Trig &T, const std::string &sid, const std::string &seq, int v, double t)
{
    const int NV = nv();
    auto sv = T.seen.find(sid);
    if (t - (sv == T.seen.end() ? -1000.0 : sv->second) > evReWindow(sid))
    {
        T.seen[sid] = t;
        T.fired[sid] = t;
        std::string e;
        bool firedNow = false;
        const int n0 = fl("qhact", 1) == 1 ? haCount(sid) : -1;
        const size_t qn0 = S.qs.log.size();
        std::string qid, guid;
        auto &rows = trigRows(T);
        auto rit = T.bySid.find(sid);
        if (rit != T.bySid.end())
        {
            qid = rows[rit->second].q;
            guid = rows[rit->second].guid;
        }
        bool ok = false;
        std::string how;
        int tr = kTrigNoGuid;
        if (fl("qtrigin", 1) == 1 && !guid.empty())
        {
            how = "TriggerManager";
            tr = E->trig_enter(guid, 0, e);
            ok = tr >= 0;
            firedNow = tr == kTrigOk;
            log(fmt("quest.qn_trig ok=%d rc=%s sid=%s seq=%s guid=%s%s%s", ok ? 1 : 0, trig_rc_name(tr), sid.c_str(),
                    seq.c_str(), guid.c_str(), vwho(v).c_str(), lf_info(e).c_str()));
            e.clear();
        }
        const int maxTries = static_cast<int>(std::max(1.0, fl("qntries", 3)));
        const bool retry = !ok && fl("qnretry", 1) == 1 && maxTries > 1 && trigRetryable(tr);
        if (!retry && (tr == kTrigNoGuid || tr == kTrigNoNative || tr == kTrigOffThread || tr == kTrigBadBuild ||
                       tr == kTrigBadGuid))
        {
            how = "XEndQuestNodeBySID";
            ok = aaCall("XEndQuestNodeBySID", sid, e);
            firedNow = ok && (fl("qhact", 1) != 1 || n0 > 0);
            log(fmt("quest.qn_end ok=%d sid=%s seq=%s%s%s", ok ? 1 : 0, sid.c_str(), seq.c_str(), vwho(v).c_str(),
                    ok ? "" : (" err=" + lf_q(e)).c_str()));
        }
        if (!ok && retry)
        {
            bool have = false;
            for (auto &x : T.pend)
                if (x.sid == sid)
                    have = true;
            if (!have)
            {
                TrigPend p;
                p.sid = sid;
                p.seq = seq;
                p.guid = guid;
                p.qid = qid;
                p.who = vwho(v);
                p.view = v;
                p.sess = E->peer_sessions_v(v);
                p.tr = tr;
                p.n0 = n0;
                p.qn0 = qn0;
                p.next = t + std::max(0.1, fl("qnretrygap", 1));
                p.tries = 1;
                p.t0 = t;
                p.held = tr == kTrigNotLoaded;
                p.hasAt = E->view_pos(v, p.at);
                if (T.pend.size() >= kMaxPend)
                {
                    auto oldest = T.pend.begin();
                    for (auto it = T.pend.begin(); it != T.pend.end(); ++it)
                        if (it->t0 < oldest->t0)
                            oldest = it;
                    log(fmt("quest.qn_pend act=expire why=cap sid=%s age_s=%.1f", oldest->sid.c_str(), t - oldest->t0));
                    T.pend.erase(oldest);
                }
                T.pend.push_back(p);
                if (p.held)
                    log(fmt("quest.qn_pend act=add rc=%s sid=%s seq=%s%s age_s=0.0", trig_rc_name(tr), sid.c_str(),
                            seq.c_str(), p.who.c_str()));
                log(fmt("quest.qn_retry act=queue rc=%s sid=%s seq=%s view=%d%s max=%d wait_s=%.1f", trig_rc_name(tr),
                        sid.c_str(), seq.c_str(), v, vwho(v).c_str(), static_cast<int>(std::max(1.0, fl("qntries", 3))),
                        std::max(0.1, fl("qnretrygap", 1))));
                nola::diag::note("B2|trig|" + sid, "retry-" + std::to_string(tr), t, [&] {
                    return fmt("quest.qn_retry act=queue rc=%s sid=%s seq=%s view=%d", trig_rc_name(tr), sid.c_str(),
                               seq.c_str(), v);
                });
            }
        }
        else
        {
            bool queued = false;
            if (ok)
            {
                if (qid.empty())
                {
                    size_t p = sid.find("_On");
                    if (p == std::string::npos)
                        p = sid.find("_Trigger");
                    if (p != std::string::npos && p > 0)
                        qid = sid.substr(0, p);
                }
                if (!qid.empty())
                {
                    queued = true;
                    bool dup = false;
                    for (auto &x : T.rt)
                        if (x.sid == sid)
                            dup = true;
                    if (!dup)
                        T.rt.push_back({sid, qid, vwho(v), how, t, qn0, n0});
                }
            }
            if (!queued && ok && fl("qhact", 1) == 1 && haKnown(sid) && !(fl("qrearm", 1) == 1 && haCount(sid) != n0))
                haZ(sid);
            if (!ok)
                nola::diag::note("B2|trig|" + sid, "fail-" + std::to_string(tr), t, [&] {
                    return fmt("quest.qn_fail rc=%s sid=%s seq=%s view=%d path=%s", trig_rc_name(tr), sid.c_str(),
                               seq.c_str(), v, how.empty() ? "none" : how.c_str());
                });
        }
        // The cjoin teleport follows a real, loaded trigger fire only: a
        // not_loaded/already receipt or an unloaded future quest node must
        // never yank the host onto the client.
        if (firedNow && on("cjoin", 0) && E->mq_sid(sid))
            E->cj_cause(sid);
    }
    else if (NV > 1)
    {
        if (t - T.dupLogAt >= 10.0)
        {
            T.dupLogAt = t;
            log(fmt("quest.qn_skip why=cooldown sid=%s seq=%s%s age_s=%.1f", sid.c_str(), seq.c_str(), vwho(v).c_str(),
                    t - sv->second));
        }
    }
}

constexpr size_t kMaxPendingPickups = 64;

void qnPickupHold(Trig &T, const std::string &sid, const std::string &seq, int v, int rn, double t)
{
    if (T.pickups.count(sid))
        return;
    if (T.pickups.size() >= kMaxPendingPickups)
    {
        auto oldest = T.pickups.begin();
        for (auto it = T.pickups.begin(); it != T.pickups.end(); ++it)
            if (it->second.first < oldest->second.first)
                oldest = it;
        log(fmt("quest.qn_pickup act=drop why=cap sid=%s", oldest->first.c_str()));
        T.pickups.erase(oldest);
    }
    auto [item, count] = qnPickupItem(sid);
    log(fmt("quest.qn_pickup act=hold sid=%s seq=%s item=%s count=%d%s", sid.c_str(), seq.c_str(),
            item.empty() ? "-" : item.c_str(), count, vwho(v).c_str()));
    T.pickups.emplace(sid,
                      TrigPickup{seq, std::move(item), count, v, E->view_pid(v), E->peer_sessions_v(v), rn, t, -1});
}

// Releases a held pickup once the host has the item and its own listener has had time to fire first.
void qnPickupTick(Trig &T, double t, Id pawn)
{
    if (!pawn || E->world_held())
        return;
    const int views = std::min(4, std::max(1, nv()));
    for (auto it = T.pickups.begin(); it != T.pickups.end();)
    {
        const std::string &sid = it->first;
        TrigPickup &p = it->second;
        if (p.view >= views || p.pid != E->view_pid(p.view) || p.session != E->peer_sessions_v(p.view) ||
            !qnIsPickup(sid) || (fl("qhstale", 1) == 1 && fl("qhact", 1) == 1 && haStale(sid, p.rearm)))
        {
            log(fmt("quest.qn_pickup act=drop why=stale sid=%s", sid.c_str()));
            it = T.pickups.erase(it);
            continue;
        }
        if (evEcho(T, sid, p.seq, t))
        {
            T.seen[sid] = t;
            it = T.pickups.erase(it);
            continue;
        }
        if (p.count > 0 && qiCount(pawn, p.item) < p.count)
        {
            p.ready = -1;
            if (t - p.first >= 30.0)
            {
                if (qnPickupListed(sid))
                    log(fmt("quest.qn_pickup act=drop why=timeout sid=%s item=%s count=%d", sid.c_str(), p.item.c_str(),
                            p.count));
                else
                {
                    log(fmt("quest.qn_pickup act=release why=timeout sid=%s seq=%s item=%s count=%d%s", sid.c_str(),
                            p.seq.c_str(), p.item.c_str(), p.count, vwho(p.view).c_str()));
                    qnFire(T, sid, p.seq, p.view, t);
                }
                it = T.pickups.erase(it);
            }
            else
                ++it;
            continue;
        }
        if (p.ready < 0)
            p.ready = t;
        // The grant fires the host's own listener; the inventory can update a tick before that fire.
        if (t - p.first < 3.0 || t - p.ready < 1.0)
        {
            ++it;
            continue;
        }
        log(fmt("quest.qn_pickup act=release sid=%s seq=%s wait_s=%.1f%s", sid.c_str(), p.seq.c_str(), t - p.first,
                vwho(p.view).c_str()));
        qnFire(T, sid, p.seq, p.view, t);
        it = T.pickups.erase(it);
    }
}

void trigTick()
{
    if (fl("ctrig", 1) != 1)
        return;
    Trig &T = trigSt();
    double t = now();
    const uint64_t epoch = E->localEpoch();
    if (epoch && T.worldEpoch && epoch != T.worldEpoch)
    {
        std::fill(T.insideIdx.begin(), T.insideIdx.end(), uint8_t{0});
        T.condPres.clear();
        T.out.clear();
        T.sent.clear();
        T.seen.clear();
        T.qseen.clear();
        T.fired.clear();
        T.selfLog.clear();
        T.hfire.clear();
        T.condIn.clear();
        condSyncHold(T);
        T.distIn.clear();
        T.rt.clear();
        T.pend.clear();
        T.pickups.clear();
        for (auto &r : T.qnRaw)
            r.clear();
        for (auto &r : T.qncRaw)
            r.clear();
        T.joinWait = false;
        T.nearAt = -100;
        T.nearCondAt = -100;
        T.near.clear();
        T.nearCond.clear();
        T.tickAt = 0;
        T.condAt = -100;
        T.distAt = -100;
        T.dupAt = -1e9;
        T.dupLogAt = -1e9;
        T.dupN = 0;
        T.qnCacheLogAt = -1e9;
        T.qnHits = 0;
        T.qnMisses = 0;
        T.qnMaxB = 0;
        if (nola::diag::enabled())
            nola::diag::note("B1|epoch", "reset", t, [&] {
                return fmt("quest.trig_epoch from=%llu to=%llu qn=%lld rows=%zu",
                           static_cast<unsigned long long>(T.worldEpoch), static_cast<unsigned long long>(epoch), T.qn,
                           T.rows.size());
            });
    }
    if (epoch)
        T.worldEpoch = epoch;
    bool sessCh[4] = {};
    bool sessReset = false;
    const int nvNow = std::min(4, std::max(1, nv()));
    for (int v = 0; v < nvNow; ++v)
    {
        const int sv = E->peer_sessions_v(v);
        if (T.sessV[v] < 0)
            T.sessV[v] = sv;
        else if (sv != T.sessV[v])
        {
            T.sessV[v] = sv;
            sessCh[v] = true;
            sessReset = true;
        }
    }
    if (sessReset)
    {
        for (int v = 0; v < nvNow; ++v)
        {
            if (!sessCh[v])
                continue;
            for (auto it = T.condIn.begin(); it != T.condIn.end();)
            {
                it->second.views.erase(v);
                it = it->second.views.empty() ? T.condIn.erase(it) : std::next(it);
            }
            for (auto it = T.distIn.begin(); it != T.distIn.end();)
            {
                it->second.views.erase(v);
                it = it->second.views.empty() ? T.distIn.erase(it) : std::next(it);
            }
            condSyncHold(T);
            T.qnRaw[v].clear();
            T.qncRaw[v].clear();
            T.pend.erase(std::remove_if(T.pend.begin(), T.pend.end(),
                                        [v, t](const TrigPend &p) {
                                            if (p.view != v)
                                                return false;
                                            if (p.held)
                                                log(fmt("quest.qn_pend act=expire why=session sid=%s age_s=%.1f",
                                                        p.sid.c_str(), t - p.t0));
                                            return true;
                                        }),
                         T.pend.end());
            for (auto it = T.pickups.begin(); it != T.pickups.end();)
                it = it->second.view == v ? T.pickups.erase(it) : std::next(it);
            if (nvNow <= 1)
            {
                T.qseen.clear();
                T.rt.clear();
            }
            else
            {
                const std::string pfx = vpfx(v);
                for (auto it = T.qseen.begin(); it != T.qseen.end();)
                    if (it->first.size() >= pfx.size() && it->first.compare(0, pfx.size(), pfx) == 0)
                        it = T.qseen.erase(it);
                    else
                        ++it;
                const std::string who = vwho(v);
                T.rt.erase(std::remove_if(T.rt.begin(), T.rt.end(), [&who](const TrigRt &r) { return r.who == who; }),
                           T.rt.end());
            }
        }
        log("quest.qn_reset why=session_changed");
    }
    if (host())
    {
        int NV = nv();
        // Held pickups belong to the pawn they were held for.
        const Id pickupPawn = E->pawn();
        if (pickupPawn != T.pickupPawn)
        {
            T.pickups.clear();
            T.pickupPawn = pickupPawn;
        }
        auto endRt = [&](const TrigRt &r) {
            if (r.h0 >= 0 && fl("qhact", 1) == 1 && haKnown(r.sid) && !haStale(r.sid, r.h0))
                haZ(r.sid);
        };
        for (size_t i = 0; i < T.rt.size();)
        {
            TrigRt &r = T.rt[i];
            bool prog = false;
            for (size_t k = r.n0; k < S.qs.log.size() && !prog; ++k)
            {
                const std::string &le = S.qs.log[k].e;
                if (le.size() > 1 && (le[0] == 'Z' || le[0] == 'H') && le[1] == ',')
                    continue;
                if (le.find(r.q) != std::string::npos)
                    prog = true;
            }
            const bool hOn = r.h0 >= 0 && fl("qhact", 1) == 1 && haKnown(r.sid);
            if (!prog && hOn && haCount(r.sid) != r.h0)
                prog = true;
            if (prog)
            {
                log(fmt("quest.qn_verdict ok=1 sid=%s%s via=%s quest=%s dt_s=%.1f", r.sid.c_str(), r.who.c_str(),
                        r.how.c_str(), r.q.c_str(), t - r.t0));
                endRt(r);
                T.rt.erase(T.rt.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (t - r.t0 >= fl("qnrwin", 12))
            {
                log(fmt("quest.qn_verdict ok=0 why=timeout sid=%s%s via=%s quest=%s dt_s=%.0f", r.sid.c_str(),
                        r.who.c_str(), r.how.c_str(), r.q.c_str(), t - r.t0));
                endRt(r);
                T.rt.erase(T.rt.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (hOn && fl("qrearm", 1) == 1 && haStale(r.sid, r.h0))
            {
                log(fmt("quest.qn_verdict ok=0 why=listener_stale sid=%s%s via=%s", r.sid.c_str(), r.who.c_str(),
                        r.how.c_str()));
                T.rt.erase(T.rt.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }
        condTick(T, t, NV);
        distTick(T, t, NV);
        for (int v = 0; v < NV; ++v)
        {
            const bool vUp = (v == 0 ? E->peer_state() == 1 : E->peer_state_v(v) == 1);
            if (!vUp)
            {
                T.qncRaw[v].clear();
            }
            else
            {
                std::string qnc = partv(v, "QNC");
                if (qnc != T.qncRaw[v])
                {
                    std::set<std::string> prev, curr;
                    for (auto &sid : gm(T.qncRaw[v], '|'))
                        if (!sid.empty())
                            prev.insert(sid);
                    T.qncRaw[v] = qnc;
                    for (auto &sid : gm(qnc, '|'))
                        if (!sid.empty())
                            curr.insert(sid);
                    for (const auto &sid : curr)
                    {
                        if (prev.count(sid))
                            continue;
                        if (isDist(sid))
                        {
                            if (fl("qdist", 1) == 1)
                                distEnter(T, v, sid);
                        }
                        else if (fl("qcondtrig", 1) == 1 && sid.find("_CondTrigger") != std::string::npos &&
                                 !isHubAutoDoorTriggerSid(sid))
                            condEnter(T, v, sid);
                    }
                    for (const auto &sid : prev)
                    {
                        if (curr.count(sid))
                            continue;
                        if (isDist(sid))
                            distLeave(T, v, sid);
                        else if (fl("qcondtrig", 1) == 1)
                            condLeave(T, v, sid);
                    }
                }
            }
            std::string qn = partv(v, "QN");
            if (qn == T.qnRaw[v])
            {
                ++T.qnHits;
                continue;
            }
            T.qnRaw[v] = qn;
            ++T.qnMisses;
            if (qn.size() > T.qnMaxB)
                T.qnMaxB = qn.size();
            for (auto &ent : gm(qn, '|'))
            {
                if (ent.size() < 5 || (ent[0] != 'h' && ent[0] != 'c' && ent[0] != 'x') || ent[1] != ',')
                    continue;
                size_t c2 = ent.find(',', 2);
                if (c2 == std::string::npos)
                    continue;
                std::string seq = ent.substr(2, c2 - 2), sid = ent.substr(c2 + 1);
                if (!all_digits(seq) || sid.empty())
                    continue;
                int rn = -1;
                {
                    size_t at = sid.rfind('@');
                    if (at != std::string::npos && all_digits(std::string_view(sid).substr(at + 1)))
                    {
                        rn = std::atoi(sid.c_str() + at + 1);
                        sid.resize(at);
                        if (sid.empty())
                            continue;
                    }
                }
                if (ent[0] == 'x')
                {
                    std::string key = vpfx(v) + sid + ":x" + seq;
                    if (!T.qseen.count(key))
                    {
                        T.qseen[key] = t;
                        if (isDist(sid))
                            distLeave(T, v, sid);
                        else if (fl("qcondtrig", 1) == 1)
                            condLeave(T, v, sid);
                    }
                }
                else if (ent[0] == 'c')
                {
                    std::string key = vpfx(v) + sid + ":" + seq;
                    if (!T.qseen.count(key))
                    {
                        T.qseen[key] = t;
                        if (isDist(sid))
                        {
                            if (fl("qdist", 1) == 1)
                                distEnter(T, v, sid);
                        }
                        else if (fl("qcondtrig", 1) == 1 && sid.find("_CondTrigger") != std::string::npos)
                        {
                            if (!isHubAutoDoorTriggerSid(sid))
                                condEnter(T, v, sid);
                        }
                        else if (isExitTriggerSid(sid) || isHubAutoDoorTriggerSid(sid))
                            T.seen[sid] = t;
                        else if (fl("qhstale", 1) == 1 && fl("qhact", 1) == 1 && haStale(sid, rn))
                        {
                            S.ha.dropped += 1;
                            log(fmt("quest.qn_skip why=stale_listener sid=%s seq=%s%s rn=%d dropped=%d", sid.c_str(),
                                    seq.c_str(), vwho(v).c_str(), rn, S.ha.dropped));
                        }
                        else if (E->trig_deny(sid, seq))
                            T.seen[sid] = t;
                        else if (evEcho(T, sid, seq, t))
                            T.seen[sid] = t;
                        else if (trSelf(T, sid, seq, t))
                            T.seen[sid] = t;
                        else if (fl("qhostpick", 1) == 1 && qnIsPickup(sid))
                            qnPickupHold(T, sid, seq, v, rn, t);
                        else
                            qnFire(T, sid, seq, v, t);
                    }
                    else
                    {
                        // Receipt dedupe is separate from entry success: the bounded
                        // retry queue owns retries, so retransmits are dropped here.
                        // Rate-limit the diagnostic so a repeating sender cannot flood it.
                        T.dupN++;
                        if (t - T.dupAt >= 10.0)
                        {
                            T.dupAt = t;
                            const long long n = T.dupN;
                            T.dupN = 0;
                            nola::diag::note("B2|qseen", "dup", t, [&] {
                                return fmt("quest.qn_dup sid=%s seq=%s view=%d count=%lld", sid.c_str(), seq.c_str(), v,
                                           n);
                            });
                        }
                    }
                }
                else
                    log(fmt("quest.qn_skip why=host_echo sid=%s seq=%s%s", sid.c_str(), seq.c_str(), vwho(v).c_str()));
            }
        }
        if (nola::diag::enabled() && t - T.qnCacheLogAt >= 60.0 && (T.qnHits || T.qnMisses))
        {
            T.qnCacheLogAt = t;
            log(nola::LogLevel::Debug,
                fmt("quest.qn_cache hits=%llu misses=%llu max_b=%zu views=%d", T.qnHits, T.qnMisses, T.qnMaxB, NV));
            T.qnHits = 0;
            T.qnMisses = 0;
            T.qnMaxB = 0;
        }
        qnPickupTick(T, t, pickupPawn);
        trigPendTick(T, t);
        if (fl("lead", 0) != 1)
            return;
    }
    if (fl("qnsrc", 0) != 0)
        return;
    if (t - T.tickAt < 0.5)
        return;
    T.tickAt = t;
    Id pw = E->pawn();
    if (!pw)
        return;
    if (!host() && fl("trigjoin", 1) == 1 && E->join_pending())
    {
        if (!T.joinWait)
        {
            T.joinWait = true;
            log("quest.trig_wait why=join_pending");
        }
        return;
    }
    if (T.joinWait)
    {
        T.joinWait = false;
        T.nearAt = -1e9;
        T.nearCondAt = -1e9;
        log("quest.trig_ready why=join_done");
    }
    V3 q;
    if (!E->pos(pw, q))
        return;
    double margin = fl("trigmargin", 150);
    double tn = fl("trignear", 40000);
    auto &rows = trigRows(T);
    if (t - T.nearAt > 5)
    {
        T.nearAt = t;
        T.near.clear();
        const double r2 = tn * tn;
        for (size_t i : T.normRows)
        {
            const TrigRow &rw = rows[i];
            const double dx = rw.x - q.x, dy = rw.y - q.y;
            if (dx * dx + dy * dy < r2)
                T.near.push_back(i);
        }
    }
    const double moveLim = std::min(5000.0, 0.25 * tn);
    const double mdx = q.x - T.nearCondPos.x, mdy = q.y - T.nearCondPos.y;
    if (t - T.nearCondAt > 5 || mdx * mdx + mdy * mdy > moveLim * moveLim)
    {
        T.nearCondAt = t;
        T.nearCondPos = q;
        T.nearCond.clear();
        const bool condOn = fl("qcondtrig", 1) == 1;
        const bool distOn = !host() && fl("qdist", 1) == 1;
        for (size_t i : T.condRows)
        {
            const TrigRow &rw = rows[i];
            const double dx = rw.x - q.x, dy = rw.y - q.y;
            const double d2 = dx * dx + dy * dy;
            if (rw.dist)
            {
                if (distOn)
                {
                    const double lim = tn + rw.bound;
                    if (T.insideIdx[i] || d2 <= lim * lim)
                        T.nearCond.push_back(i);
                }
                else if (!host())
                {
                    if (T.insideIdx[i])
                    {
                        T.insideIdx[i] = 0;
                        T.qn += 1;
                        T.out.push_back({rw.sid, t, T.qn, -1, true});
                    }
                }
            }
            else if (condOn)
            {
                const double lim = tn + rw.bound + 2.0 * margin;
                if (T.insideIdx[i] || d2 <= lim * lim)
                    T.nearCond.push_back(i);
            }
        }
    }
    auto evalNear = [&](const std::vector<size_t> &list) {
        for (size_t idx : list)
        {
            const TrigRow &r = T.rows[idx];
            bool inside = trigInside(r, q, margin);
            const bool was = T.insideIdx[idx] != 0;
            if (r.cond)
            {
                if (inside != was)
                {
                    T.qn += 1;
                    if (!host())
                    {
                        T.out.push_back({r.sid, t, T.qn, -1, !inside});
                        if (inside)
                            T.condPres.insert(r.sid);
                        else
                            T.condPres.erase(r.sid);
                    }
                    log(nola::LogLevel::Debug, fmt("quest.trig_cond act=%s sid=%s quest=%s", inside ? "enter" : "leave",
                                                   r.sid.c_str(), r.q.c_str()));
                }
                else if (inside && !host())
                    T.condPres.insert(r.sid);
            }
            else if (inside && !was)
            {
                auto sv = T.sent.find(r.sid);
                if (t - (sv == T.sent.end() ? -1000.0 : sv->second) > evReWindow(r.sid))
                {
                    T.qn += 1;
                    T.sent[r.sid] = t;
                    if (!host())
                        T.out.push_back({r.sid, t, T.qn});
                    if (!trLate(T, r.sid, t))
                    {
                        try
                        {
                            E->trig_entered(r.sid, r.x, r.y, r.z);
                        }
                        catch (...)
                        {
                        }
                    }
                    log(fmt("quest.trig_enter sid=%s quest=%s dist_cm=%.0f", r.sid.c_str(), r.q.c_str(),
                            std::sqrt((r.x - q.x) * (r.x - q.x) + (r.y - q.y) * (r.y - q.y))));
                }
            }
            T.insideIdx[idx] = inside ? 1 : 0;
        }
    };
    evalNear(T.near);
    evalNear(T.nearCond);
}

std::string trigOut()
{
    if (!S.trig || host())
        return "";
    Trig &T = *S.trig;
    double t = now();
    double hold = fl("qnkeep", 1) == 1 ? std::max(3.0, fl("peersilent", 10) + 2) : 3.0;
    std::vector<TrigOut> keep;
    for (auto &e : T.out)
        if (t - e.at < hold)
            keep.push_back(e);
    T.out = keep;
    if (keep.empty())
        return "";
    if (fl("qrelay", 1) != 1)
        return "";
    std::vector<std::string> q;
    for (auto &e : keep)
        q.push_back(e.leave    ? fmt("x,%lld,%s", e.seq, e.sid.c_str())
                    : e.n >= 0 ? fmt("c,%lld,%s@%d", e.seq, e.sid.c_str(), e.n)
                               : fmt("c,%lld,%s", e.seq, e.sid.c_str()));
    return "#QN:" + join(q, "|");
}

std::string condPresOut()
{
    if (!S.trig || host() || fl("ctrig", 1) != 1 || fl("qrelay", 1) != 1)
        return "";
    const Trig &T = *S.trig;
    if (T.condPres.empty())
        return "";
    std::string out = "#QNC:";
    bool first = true;
    for (const auto &sid : T.condPres)
    {
        if (!first)
            out.push_back('|');
        first = false;
        out.append(sid);
    }
    return out;
}

void qlogLoad();

Qd &qdSt()
{
    if (!S.qd)
    {
        S.qd.emplace();
        S.qd->logAt = now();
    }
    return *S.qd;
}

std::string qdJ()
{
    if (fl("qdivj", 0) != 1)
        return "-";
    int c[4] = {0, 0, 0, 0};
    if (!E->journal(c))
        return "-";
    return fmt("%d.%d.%d.%d", c[0], c[1], c[2], c[3]);
}

std::string qdQuest(const std::string &sid)
{
    Qd &D = qdSt();
    if (!D.qmapSet)
    {
        D.qmapSet = true;
        if (S.trig)
        {
            for (auto &r : trigRows(*S.trig))
                D.qmap[r.sid] = r.q;
        }
        else
        {
            std::vector<TrigRow> tmp;
            trigLoad(tmp);
            for (auto &r : tmp)
                D.qmap[r.sid] = r.q;
        }
    }
    auto it = D.qmap.find(sid);
    if (it != D.qmap.end())
        return it->second;
    if (const EvRow *er = evRow(sid))
        return er->q;
    size_t p = sid.find("_OnTrigger");
    if (p != std::string::npos)
        return sid.substr(0, p);
    size_t u = sid.find('_');
    if (u != 0)
    {
        if (u == std::string::npos)
            return sid;
        return sid.substr(0, u);
    }
    return sid;
}

size_t qdN0(Qd &D, double stepT, size_t n)
{
    size_t v = D.hist.empty() ? n : D.hist[0].n;
    for (auto &h : D.hist)
    {
        if (h.at <= stepT)
            v = h.n;
        else
            break;
    }
    return v;
}

bool qdConf(const std::string &q, std::optional<size_t> n0, std::string &ev)
{
    auto &L = S.qs.log;
    std::string pre = q + "_";
    for (size_t i = (n0 ? *n0 : L.size()) + 1; i <= L.size(); ++i)
    {
        const std::string &e = L[i - 1].e;
        auto f = gm(e, ',');
        std::optional<std::string> sid;
        bool jg = !f.empty() && (f[0] == "J" || f[0] == "G");
        if (jg && f.size() >= 5)
            sid = f[4];
        else if (f.size() >= 2)
            sid = f[1];
        if ((!f.empty() && f[0] == "J" && f.size() >= 2 && f[1] == q) || (sid && starts(*sid, pre)))
        {
            ev = e;
            return true;
        }
    }
    return false;
}

bool qdOpen(const Qd &D, int v)
{
    if (fl("qdroll1", 1) != 1 || v < 0 || v >= 4)
        return false;
    return (v == 0 ? D.rn : D.vrn[(size_t)v]) > D.ack[(size_t)v];
}

void qdRollV(Qd &D, const std::string &sid, const std::set<int> &views, const std::string &q, const std::string &ev)
{
    std::vector<std::string> who;
    for (int v : views)
    {
        if (v < 0 || v >= 4 || D.wonV[sid].count(v))
            continue;
        D.wonV[sid].insert(v);
        if (qdOpen(D, v))
            continue;
        if (v == 0)
        {
            D.rn += 1;
            D.rsid = sid;
        }
        else
        {
            D.vrn[(size_t)v] += 1;
            D.vrsid[(size_t)v] = sid;
        }
        who.push_back(fmt("%d:#%lld", E->view_pid(v), v == 0 ? D.rn : D.vrn[(size_t)v]));
    }
    if (who.empty())
        return;
    log(fmt("quest.qdiv act=host_win sid=%s quest=%s why=%s targets=%s", sid.c_str(), q.c_str(), lf_q(ev).c_str(),
            lf_q(join(who, ",")).c_str()));
}

void qdFix(Qd &D, const std::string &sid, QdPend p, double t)
{
    bool test = starts(sid, "S2QDIVTEST_");
    bool conf;
    std::string ev;
    if (test)
    {
        conf = starts(sid, "S2QDIVTEST_C");
        ev = "test_s1";
    }
    else
    {
        conf = qdConf(p.q, p.n0, ev);
        if (!conf)
            ev = "nil";
    }
    D.done[sid] = p.stepT;
    D.pend.erase(sid);
    if (!conf)
    {
        bool ok = true;
        std::string e = "test_s1_skip";
        if (!test)
        {
            if (S.trig)
            {
                S.trig->seen[sid] = t;
                S.trig->fired[sid] = t;
            }
            e.clear();
            ok = aaCall("XEndQuestNodeBySID", sid, e);
            if (ok && on("cjoin", 0) && E->mq_sid(sid) && (fl("qhact", 1) != 1 || haCount(sid) > 0))
                E->cj_cause(sid);
        }
        if (ok)
        {
            D.rep[sid] = t;
            D.nrep += 1;
            log(fmt("quest.qdiv act=repair ok=1 sid=%s quest=%s age_s=%.0f%s", sid.c_str(), p.q.c_str(), t - p.stepT,
                    test ? (" why=" + e).c_str() : ""));
            return;
        }
        ev = "repeat_failed:" + e;
    }
    if (fl("qdivroll", 1) != 1)
    {
        log(fmt("quest.qdiv act=log_only why=qdivroll_off sid=%s quest=%s ev=%s", sid.c_str(), p.q.c_str(),
                lf_q(ev).c_str()));
        return;
    }
    if (nv() > 1)
    {
        D.nroll += 1;
        qdRollV(D, sid, p.views, p.q, ev);
        return;
    }
    D.rn += 1;
    D.rsid = sid;
    D.nroll += 1;
    log(fmt("quest.qdiv act=host_win sid=%s quest=%s rn=%lld ev=%s", sid.c_str(), p.q.c_str(), D.rn, lf_q(ev).c_str()));
}

void qdHost(Qd &D, double t)
{
    Id pw = E->pawn();
    if (!pw)
    {
        if (D.hostPawn)
            D.hostPawnAt = t;
        D.pend.clear();
        return;
    }
    if (D.hostPawn && pw != D.hostPawn)
    {
        D.hostPawnAt = t;
        D.pend.clear();
    }
    D.hostPawn = pw;
    if (SQ().rbCheckPending || !E->ql_settled() || (t - D.hostPawnAt < 15.0))
    {
        D.pend.clear();
        return;
    }
    auto &L = S.qs.log;
    if (t - (D.histAt ? *D.histAt : -1e9) >= 5)
    {
        D.histAt = t;
        D.hist.push_back({t, L.size()});
        while (D.hist.size() >= 2 && t - D.hist[0].at > fl("qdivkeep", 600) + 60)
            D.hist.erase(D.hist.begin());
    }
    int NV = nv();
    struct Cand
    {
        std::string sid;
        double age = 0;
        int v = 0;
    };
    std::vector<Cand> cand;
    std::map<std::string, std::set<int>> seenV;
    bool any = false;
    for (int v = 0; v < NV; ++v)
    {
        std::string s;
        if (!has_partv(v, "QD", s) || !starts(s, "c,"))
        {
            if (v == 0)
                D.peerJ.reset();
            continue;
        }
        any = true;
        size_t sc = s.find(';');
        std::string head = sc == std::string::npos ? s : s.substr(0, sc);
        std::string list = sc == std::string::npos ? std::string() : s.substr(sc + 1);
        if (v == 0)
        {
            std::string r = head.substr(2);
            size_t c = r.find(',');
            D.peerJ = c == std::string::npos ? r : r.substr(0, c);
        }
        auto hp = split_keep(head, ',');
        if (v < 4 && hp.size() >= 3 && all_digits(hp[2]))
            D.ack[(size_t)v] = std::atoll(hp[2].c_str());
        for (auto &ent : gm(list, '|'))
        {
            size_t c = ent.rfind(':');
            if (c == std::string::npos || c == 0)
                continue;
            std::string sid = ent.substr(0, c), ages = ent.substr(c + 1);
            if (!all_digits(ages))
                continue;
            seenV[sid].insert(v);
            cand.push_back({sid, std::atof(ages.c_str()), v});
        }
    }
    if (!any)
    {
        D.peerJ.reset();
        D.peer = false;
        return;
    }
    D.peer = true;
    bool lead = E->lead_mine();
    std::vector<std::string> fix;
    for (auto &cd : cand)
    {
        const std::string &sid = cd.sid;
        // A guest's pickup the host still holds, or one it has not collected, is not a divergence to fix.
        if ((S.trig && S.trig->pickups.count(sid)) || qnPickupLacksItem(sid))
        {
            D.pend.erase(sid);
            continue;
        }
        double age = cd.age;
        double stepT = t - age;
        double cov = -1e9;
        double covWin = fl("trigre", 30);
        const EvRow *er = evRow(sid);
        if (S.trig)
        {
            // Trigger entries may stay held (lockbehind, loaders) far longer than trigre while
            // the client catches up, so their coverage window is the wider one. Quest-event
            // fires keep the configured window: qdmir owns that echo policy.
            const double heldWin = er ? fl("trigre", 30) : std::max(fl("trigre", 30), 60.0);
            auto f = S.trig->fired.find(sid);
            if (f != S.trig->fired.end())
            {
                cov = std::max(cov, f->second);
                covWin = std::max(covWin, heldWin);
            }
            auto se = S.trig->sent.find(sid);
            if (se != S.trig->sent.end())
            {
                cov = std::max(cov, se->second);
                covWin = std::max(covWin, heldWin);
            }
            auto h = S.trig->hfire.find(sid);
            if (h != S.trig->hfire.end())
            {
                cov = std::max(cov, h->second);
                // The wider mirror window follows qdmir; without it the event keeps trigre.
                if (fl("qdmir", 1) == 1)
                    covWin = std::max(covWin, 60.0);
            }
        }
        auto rp = D.rep.find(sid);
        if (rp != D.rep.end())
            cov = std::max(cov, rp->second);
        auto dn = D.done.find(sid);
        bool own = false;
        if (S.trig && fl("qdmir", 1) == 1)
        {
            auto h = S.trig->hfire.find(sid);
            own = h != S.trig->hfire.end() && er && (!er->rep || stepT - h->second <= evReWindow(sid));
        }
        if (qdOpen(D, cd.v))
        {
            auto pi = D.pend.find(sid);
            if (pi != D.pend.end())
            {
                pi->second.views.erase(cd.v);
                if (pi->second.views.empty())
                    D.pend.erase(pi);
            }
            continue;
        }
        if (own || cov >= stepT - covWin || (dn != D.done.end() && dn->second >= stepT - 15))
        {
            auto wv = D.wonV.find(sid);
            if (NV > 1 && wv != D.wonV.end() && !wv->second.count(cd.v) && age >= fl("qdivm", 20))
                qdRollV(D, sid, {cd.v}, qdQuest(sid), "host_already_won");
            D.pend.erase(sid);
        }
        else if (age >= fl("qdivm", 20))
        {
            auto pi = D.pend.find(sid);
            if (pi == D.pend.end())
            {
                QdPend p;
                p.first = t;
                p.stepT = stepT;
                p.n0 = qdN0(D, stepT, L.size());
                p.q = qdQuest(sid);
                pi = D.pend.emplace(sid, p).first;
                log(fmt("quest.qdiv act=detect sid=%s quest=%s age_s=%d%s", sid.c_str(), pi->second.q.c_str(),
                        static_cast<int>(age), vwho(cd.v).c_str()));
            }
            pi->second.views.insert(cd.v);
            if (fl("lead", 0) != 1)
                pi->second.why = "lead_off";
            else if (lead)
                pi->second.why = "host_leads";
            else if (NV == 1)
                qdFix(D, sid, pi->second, t);
            else if (std::find(fix.begin(), fix.end(), sid) == fix.end())
                fix.push_back(sid);
        }
    }
    for (auto &sid : fix)
    {
        auto pi = D.pend.find(sid);
        if (pi != D.pend.end())
            qdFix(D, sid, pi->second, t);
    }
    for (auto it = D.pend.begin(); it != D.pend.end();)
    {
        auto sv = seenV.find(it->first);
        if (sv == seenV.end())
            it = D.pend.erase(it);
        else
        {
            if (NV > 1)
            {
                std::set<int> keep;
                for (int v : it->second.views)
                    if (sv->second.count(v))
                        keep.insert(v);
                it->second.views = keep;
            }
            ++it;
        }
    }
}

void qdRoll(Qd &D, double t)
{
    if (!D.roll)
        return;
    QdRoll &R = *D.roll;
    std::string sid = R.sid;
    if (starts(sid, "S2QDIVTEST_"))
    {
        D.roll.reset();
        log("quest.qdiv act=roll_test sid=" + lf_q(sid));
        return;
    }
    if (fl("qdivroll", 1) != 1 || fl("n7", 0) != 1 || fl("csave", 0) != 1 || fl("qrollback", 0) != 1)
    {
        D.roll.reset();
        log("quest.qdiv act=roll_skip why=flags_off sid=" + lf_q(sid));
        return;
    }
    double gap = fl("qdivgap", 90);
    if (t < D.rollAt + gap)
    {
        if (!R.held)
        {
            R.held = true;
            log(fmt("quest.qdiv act=roll_hold sid=%s rn=%lld dt_s=%.0f gap_s=%.0f", sid.c_str(), R.rn, t - D.rollAt,
                    gap));
        }
        R.at = t;
        return;
    }
    if (!E->n7_idle() || SQ().rbWait)
    {
        if (t - R.at > 120)
        {
            D.roll.reset();
            log("quest.qdiv act=roll_giveup why=n7_busy sid=" + lf_q(sid));
        }
        return;
    }
    // A follow issued on an earlier tick can arm lshold while the save layer still reports idle (a host
    // reload resets the stage before the engine deserializes). That reload IS the rollback: keeping the
    // roll pending would re-arm the same reload as soon as the save layer's load cooldown expires.
    if (R.said && E->lshold_busy())
    {
        D.roll.reset();
        D.rollAt = t;
        return;
    }
    if (!R.said)
    {
        R.said = true;
        log(fmt("quest.qdiv act=roll_start sid=%s rn=%lld", sid.c_str(), R.rn));
    }
    double at = R.at;
    bool armed = E->n7_follow();
    if (armed || !E->n7_idle() || E->lshold_busy())
    {
        D.roll.reset();
        D.rollAt = t;
    }
    else if (t - at > 120)
    {
        D.roll.reset();
        log("quest.qdiv act=roll_giveup why=timeout sid=" + lf_q(sid));
    }
}

void qdBuild(Qd &D, double t)
{
    std::string j = qdJ();
    D.myJ = j;
    if (host())
    {
        int NV = nv();
        if (NV > 1)
        {
            for (int v = 0; v < NV; ++v)
            {
                std::vector<std::string> p;
                for (auto &[sid, x] : D.pend)
                    if (x.views.count(v))
                        p.push_back(sid);
                std::sort(p.begin(), p.end());
                std::string o = fmt("#QD:h,%s,%lld,%s,%d;%s", j.c_str(), v == 0 ? D.rn : D.vrn[(size_t)v],
                                    v == 0 ? D.rsid.c_str() : D.vrsid[(size_t)v].c_str(), D.nrep, join(p, "|").c_str());
                if (v == 0)
                    D.out = o;
                else
                    D.vout[(size_t)v] = o;
            }
        }
        else
        {
            std::vector<std::string> p;
            for (auto &[sid, x] : D.pend)
                p.push_back(sid);
            std::sort(p.begin(), p.end());
            D.out = fmt("#QD:h,%s,%lld,%s,%d;%s", j.c_str(), D.rn, D.rsid.c_str(), D.nrep, join(p, "|").c_str());
        }
    }
    else
    {
        struct A
        {
            std::string sid;
            double age;
        };
        std::vector<A> arr;
        if (S.trig)
        {
            // The trigger table is loaded by trigTick; never pull it in from the #QD builder
            // (it would emit a load line on paths that run without trigger tracking).
            const std::vector<TrigRow> *rows = nullptr;
            if (fl("qdivmute", 1) == 1 && S.trig->rowsLoaded)
                rows = &trigRows(*S.trig);
            for (auto &[sid, at] : S.trig->sent)
            {
                if (isLocalNotifyTrigger(sid))
                    continue;
                if (rows)
                {
                    // A host_only quest is muted on the client, so its triggers are not real
                    // divergence candidates: reporting them made the host repair steps it had
                    // already executed (forced reload mid-elevator).
                    auto tr = S.trig->bySid.find(sid);
                    if (tr != S.trig->bySid.end() && tr->second < rows->size() && E->quest_muted((*rows)[tr->second].q))
                    {
                        if (!S.qc)
                            S.qc.emplace();
                        if (S.qc->divMuted.insert(sid).second)
                            log(fmt("quest.qdiv_skip why=host_only sid=%s quest=%s", sid.c_str(),
                                    (*rows)[tr->second].q.c_str()));
                        continue;
                    }
                }
                double age = t - at;
                if (age >= 0 && age <= fl("qdivkeep", 600))
                    arr.push_back({sid, age});
            }
        }
        std::stable_sort(arr.begin(), arr.end(), [](const A &a, const A &b) { return a.age < b.age; });
        std::vector<std::string> v;
        size_t lim = static_cast<size_t>(std::max(0.0, fl("qdivn", 12)));
        for (size_t i = 0; i < arr.size() && i < lim; ++i)
            v.push_back(fmt("%s:%d", arr[i].sid.c_str(), static_cast<int>(std::floor(arr[i].age))));
        D.out = fmt("#QD:c,%s,%lld;%s", j.c_str(), D.rnDone, join(v, "|").c_str());
    }
    D.outAt = t;
}

Qb &qbSt()
{
    if (!S.qb)
    {
        S.qb.emplace();
        S.qb->epoch = E->unix_time() % 1000000;
    }
    return *S.qb;
}

std::string qbLc(const std::string &s)
{
    std::string o = s;
    for (auto &c : o)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

bool qbTab(Qb &B)
{
    if (B.loaded != 0)
        return B.loaded > 0;
    B.loaded = -1;
    std::string text;
    if (!E->data("s2u_qbranch.tsv", text))
    {
        log(nola::LogLevel::Warn, "qbranch.load ok=0 why=not_found file=s2u_qbranch.tsv");
        return false;
    }
    for (auto &ln : lines(text))
    {
        auto c = split_keep(ln, '\t');
        if (c.size() >= 5 && c[0] == "N" && !c[1].empty() && c[2].size() == 1)
        {
            QbNode n;
            n.kind = c[2][0];
            n.q = c[3];
            if (c[4] != "-")
                n.pins = words(c[4]);
            B.byH[qcHash(c[1])] = c[1];
            B.lcN[qbLc(c[1])] = c[1];
            B.tab[c[1]] = std::move(n);
        }
        else if (c.size() >= 3 && c[0] == "A" && !c[1].empty())
        {
            B.ans[c[1]] = c[2];
            B.ansH[qcHash(c[1])] = c[1];
            B.lcA[qbLc(c[1])] = c[1];
        }
    }
    if (B.tab.empty())
    {
        log(nola::LogLevel::Warn, "qbranch.load ok=0 why=empty file=s2u_qbranch.tsv");
        return false;
    }
    B.loaded = 1;
    return true;
}

bool qbOn()
{
    return E && fl("qbranch", 1) == 1 && qbTab(qbSt());
}

const char *qbKind(char k)
{
    switch (k)
    {
    case 'D':
        return "dialog";
    case 'I':
        return "if";
    case 'R':
        return "random";
    case 'B':
        return "behavior";
    case 'C':
        return "container";
    case 'E':
        return "bridge_event";
    case 'W':
        return "tutorial";
    case 'T':
        return "infotopic";
    default:
        return "node";
    }
}

const std::string *qbName(const std::map<std::string, std::string> &lc, const std::string &s)
{
    auto it = lc.find(qbLc(s));
    return it == lc.end() ? nullptr : &it->second;
}

int qbPin(const QbNode &N, const std::string &pin)
{
    if (pin.empty())
        return -1;
    std::string p = qbLc(pin);
    for (size_t i = 0; i < N.pins.size(); ++i)
        if (qbLc(N.pins[i]) == p)
            return static_cast<int>(i);
    return -2;
}

std::string qbPinS(const QbNode &N, int k)
{
    return k >= 0 && k < static_cast<int>(N.pins.size()) ? N.pins[static_cast<size_t>(k)] : std::string();
}

std::string qbShow(const std::string &p)
{
    return p.empty() ? std::string("none") : p;
}

void qbTrim(std::vector<QbRec> &v, double t)
{
    double keep = fl("qbkeep", 900);
    size_t lim = static_cast<size_t>(std::max(1.0, fl("qbn", 48)));
    size_t per = static_cast<size_t>(std::max(1.0, fl("qbper", 4)));
    std::map<std::string, size_t> n;
    std::vector<QbRec> k;
    for (auto it = v.rbegin(); it != v.rend(); ++it)
    {
        if (t - it->tp > keep || k.size() >= lim || n[it->node] >= per)
            continue;
        n[it->node] += 1;
        k.push_back(*it);
    }
    v.assign(k.rbegin(), k.rend());
}

const QbRec *qbFind(Qb &B, const std::string &node, bool fin)
{
    const QbRec *best = nullptr;
    for (auto &[k, r] : B.peer)
        if (r.node == node && r.fin == fin && !B.used.count(k) && r.tp >= B.loadAt && (!best || r.seq < best->seq))
            best = &r;
    return best;
}

bool qbBusy(Qb &B)
{
    std::string why;
    if (!E->busy(why))
    {
        B.busy.clear();
        return false;
    }
    if (B.busy.empty())
        B.ndefer += 1;
    B.busy = why.empty() ? std::string("busy") : why;
    return true;
}

std::string qbHeldKey(const std::string &node, const std::string &pin, bool fin)
{
    return fin ? node + "#" : node + "#" + qbLc(pin);
}

int qbForce(Qb &B, const std::string &node, const std::string &pin, bool fin, std::string &err)
{
    if (!E->pawn())
    {
        err.clear();
        return 0;
    }
    B.forcing = node;
    int r = E->qb_force(node, B.tab[node].q, pin, fin, err);
    B.forcing.clear();
    if (r > 0)
    {
        B.nforce += 1;
        B.done.insert(qbHeldKey(node, pin, fin));
    }
    else if (r < 0)
        B.nerr += 1;
    return r;
}

int qbFire(const std::string &node0, const std::string &pin, bool fin, std::string &sub)
{
    if (!qbOn())
        return 0;
    Qb &B = qbSt();
    const std::string *nm = qbName(B.lcN, node0);
    if (!nm || qbLc(B.forcing) == qbLc(*nm))
        return 0;
    const std::string node = *nm;
    const QbNode &N = B.tab[node];
    if (pin.empty() && N.kind != 'T')
        return 0;
    int k = qbPin(N, pin);
    if (k == -2)
        return 0;
    double t = now();
    if (host())
    {
        Id pw = E->pawn();
        if (pw && pw != B.hostPawnAt)
        {
            if (B.hostPawnAt)
            {
                B.spam.clear();
                B.txPulseAt = -1e9;
            }
            B.hostPawnAt = pw;
        }
        const int qbper = static_cast<int>(std::max(1.0, fl("qbper", 4)));
        const int qbmaxhz = static_cast<int>(std::max(1.0, fl("qbmaxhz", 16)));
        const std::string cpin = qbPinS(N, k);
        const int cfin = fin ? 1 : 0;
        QbSpam &sp = B.spam[node];
        const bool same = (sp.streak > 0 && sp.pin == cpin && sp.fin == cfin);
        if (t - sp.winAt >= 1.0)
        {
            sp.winAt = t;
            sp.winCnt = 0;
        }
        sp.winCnt += 1;
        if (!same)
        {
            // Pin/fin flip or first fire: never coalesce; record & transmit immediately.
            sp.pin = cpin;
            sp.fin = cfin;
            sp.streak = 1;
            sp.lastAt = t;
        }
        else
        {
            const double dt = t - sp.lastAt;
            if (dt < 0.5)
                sp.streak += 1;
            else
                sp.streak = 1;
            if ((dt < 0.5 && sp.streak >= qbper) || sp.winCnt > qbmaxhz)
            {
                // Only coalesce if a matching (node, pin, fin) entry still exists in B.mine
                // (prevents qbn=48 eviction blackhole).
                auto it = B.mine.end();
                for (auto rit = B.mine.rbegin(); rit != B.mine.rend(); ++rit)
                {
                    if (rit->node == node && rit->pin == k && rit->fin == fin)
                    {
                        it = rit.base() - 1;
                        break;
                    }
                }
                if (it != B.mine.end())
                {
                    it->tp = t;
                    sp.lastAt = t;
                    B.ncoal += 1;
                    return 0;
                }
            }
            sp.lastAt = t;
        }
        B.seq += 1;
        QbRec r;
        r.key = std::to_string(B.seq);
        r.seq = B.seq;
        r.node = node;
        r.pin = k;
        r.fin = fin;
        r.tp = t;
        B.mine.push_back(r);
        qbTrim(B.mine, t);
        B.nrec += 1;
        return 0;
    }
    if (!qcPeerUp(0))
        return 0;
    std::string hk = qbHeldKey(node, pin, fin);
    if (const QbRec *r = qbFind(B, node, fin))
    {
        B.used.insert(r->key);
        B.held.erase(hk);
        if (r->pin == k)
        {
            B.nok += 1;
            return 0;
        }
        sub = qbPinS(N, r->pin);
        B.nsub += 1;
        B.done.insert(qbHeldKey(node, sub, fin));
        log(fmt("qbranch.sub kind=%s node=%s quest=%s from=%s to=%s", qbKind(N.kind), node.c_str(), N.q.c_str(),
                qbShow(pin).c_str(), qbShow(sub).c_str()));
        return 1;
    }
    if (!fin && B.done.count(hk))
    {
        B.ndup += 1;
        return 2;
    }
    QbHeld &h = B.held[hk];
    if (h.n == 0)
    {
        h.node = node;
        h.at = t;
        B.nhold += 1;
        log(fmt("qbranch.hold kind=%s node=%s quest=%s pin=%s", qbKind(N.kind), node.c_str(), N.q.c_str(),
                qbShow(pin).c_str()));
    }
    h.n += 1;
    h.pin = qbPinS(N, k);
    h.fin = fin;
    return 2;
}

bool qbAnswer(const std::string &phrase0)
{
    if (!host() && E->in_scene() && qcPeerUp(0))
    {
        Qb &B = qbSt();
        if (qbLc(B.mirror) != qbLc(phrase0))
        {
            double t = now();
            B.nref += 1;
            if (t - B.noteAt >= 4)
            {
                B.noteAt = t;
                E->screen("s2m_session_qb", nola_text::tx(nola_text::T::qb_host_only), 6);
            }
            return false;
        }
        return true;
    }
    if (!qbOn() || fl("qbgate", 1) != 1)
        return true;
    Qb &B = qbSt();
    const std::string *nm = qbName(B.lcA, phrase0);
    if (!nm)
        return true;
    const std::string phrase = *nm;
    const std::string &dlg = B.ans[phrase];
    double t = now();
    if (host())
    {
        B.seq += 1;
        QbRec r;
        r.key = std::to_string(B.seq);
        r.seq = B.seq;
        r.node = phrase;
        r.tp = t;
        B.picks.push_back(r);
        qbTrim(B.picks, t);
        if (g_io_urgent)
            g_io_urgent("qb_pick");
        return true;
    }
    if (!qcPeerUp(0) || B.mirror == phrase)
        return true;
    B.nref += 1;
    if (t - B.noteAt >= 4)
    {
        B.noteAt = t;
        E->screen("s2m_session_qb", nola_text::tx(nola_text::T::qb_host_only), 6);
    }
    auto f = B.refAt.find(phrase);
    if (f == B.refAt.end() || t - f->second >= 10)
    {
        log(fmt("qbranch.refuse phrase=%s dlg=%s why=host_only", phrase.c_str(), dlg.c_str()));
        B.refAt[phrase] = t;
    }
    return false;
}

bool qbCanMirror(const Qb &B, const std::string &phrase)
{
    if (g_sb.in_vendor && g_sb.in_vendor())
        return false;
    auto da = B.ans.find(phrase);
    if (da != B.ans.end())
    {
        auto nt = B.tab.find(da->second);
        if (nt != B.tab.end() && E->quest_muted(nt->second.q))
            return g_sb.scene_take && g_sb.scene_take();
    }
    return true;
}

void qbOnShow(const std::string &phrase0)
{
    if (host() || !qbOn() || fl("qbmirror", 1) != 1 || !qcPeerUp(0))
        return;
    Qb &B = qbSt();
    const std::string *nm = qbName(B.lcA, phrase0);
    if (!nm)
        return;
    const std::string phrase = *nm;
    if (!qbCanMirror(B, phrase))
        return;
    double t = now();
    for (auto &[k, r] : B.peerA)
    {
        if (r.node != phrase || B.used.count(k) || r.tp < B.loadAt || t - r.tp > fl("qbkeep", 900))
            continue;
        B.used.insert(k);
        std::string ph = r.node;
        std::string dlg = B.ans[ph];
        E->post_dlg_pick(ph, [ph, dlg]() {
            if (!E || !S.qb || !E->dlg_has(ph))
                return;
            Qb &B2 = *S.qb;
            if (!qbCanMirror(B2, ph))
                return;
            std::string e;
            B2.mirror = ph;
            bool ok = E->dlg_pick(ph, e);
            B2.mirror.clear();
            if (ok)
                B2.nmir += 1;
            else
                B2.nerr += 1;
            log(fmt("qbranch.mirror ok=%d act=immediate phrase=%s dlg=%s%s", ok ? 1 : 0, ph.c_str(), dlg.c_str(),
                    ok ? "" : (" err=" + lf_q(e)).c_str()));
        });
        break;
    }
}

std::string qbSig(const std::string &s)
{
    std::string_view body(s);
    if (body.rfind("#QB:", 0) == 0)
        body.remove_prefix(4);
    auto sec = split_keep(body, ';');
    if (sec.size() < 3)
        return s;
    std::string out = sec[0];
    out.push_back(';');
    auto stripAge = [&](const std::string &list) {
        bool first = true;
        for (const auto &ent : gm(list, '|'))
        {
            if (!first)
                out.push_back('|');
            first = false;
            size_t c = ent.rfind(':');
            out.append(c == std::string::npos ? ent : ent.substr(0, c));
        }
    };
    stripAge(sec[1]);
    out.push_back(';');
    stripAge(sec[2]);
    return out;
}

std::string qbOut()
{
    if (!E || !host() || fl("qbranch", 1) != 1 || !S.qb || S.qb->loaded <= 0)
        return "";
    Qb &B = *S.qb;
    double t = now();
    int psk = 0;
    const int nviews = nv();
    for (int v = 0; v < nviews; ++v)
        psk = psk * 131 + E->peer_state_v(v) * 31 + E->peer_sessions_v(v);
    psk = psk * 131 + nviews;
    Id pw = E->pawn();
    const bool hostReload = (pw && B.hostPawnAt && pw != B.hostPawnAt);
    if (pw && pw != B.hostPawnAt)
    {
        if (B.hostPawnAt)
            B.spam.clear();
        B.hostPawnAt = pw;
    }
    if (B.mine.empty() && B.picks.empty())
    {
        B.txEpoch = -1;
        B.txSeq = -1;
        B.txMine = 0;
        B.txPicks = 0;
        B.txPeerKey = psk;
        B.txPulseAt = -1e9;
        B.txOut.clear();
        return "";
    }
    const bool changed =
        (B.epoch != B.txEpoch || B.seq != B.txSeq || B.mine.size() != B.txMine || B.picks.size() != B.txPicks);
    const bool peerChanged = (psk != B.txPeerKey);
    const double period = fl("qbperiod", 2.5);
    const bool duePeriodic = (!changed && !peerChanged && !hostReload && (t - B.txPulseAt >= period - 1e-3));
    if (changed || peerChanged || hostReload || duePeriodic)
    {
        const size_t mine0 = B.mine.size(), picks0 = B.picks.size();
        qbTrim(B.mine, t);
        qbTrim(B.picks, t);
        if (B.mine.empty() && B.picks.empty())
        {
            B.txEpoch = -1;
            B.txSeq = -1;
            B.txMine = 0;
            B.txPicks = 0;
            B.txPeerKey = psk;
            B.txPulseAt = -1e9;
            B.txOut.clear();
            return "";
        }
        const bool trimmed = (B.mine.size() != mine0 || B.picks.size() != picks0);
        if (changed || peerChanged || hostReload || trimmed || B.txOut.empty())
        {
            std::vector<std::string> a, b;
            for (auto &r : B.mine)
                a.push_back(fmt("%lld:%08x:%d:%d:%d", r.seq, qcHash(r.node), r.pin, r.fin ? 1 : 0,
                                static_cast<int>(std::floor(t - r.tp))));
            for (auto &r : B.picks)
                b.push_back(fmt("%lld:%08x:%d", r.seq, qcHash(r.node), static_cast<int>(std::floor(t - r.tp))));
            B.txOut = fmt("#QB:%lld;%s;%s", B.epoch, join(a, "|").c_str(), join(b, "|").c_str());
            ++B.txEmit;
        }
        B.txEpoch = B.epoch;
        B.txSeq = B.seq;
        B.txMine = B.mine.size();
        B.txPicks = B.picks.size();
        B.txPeerKey = psk;
        B.txPulseAt = t;
        if (duePeriodic)
            ++B.ntxPulse;
    }
    else
        ++B.txSkip;
    return B.txOut;
}

void qdLog(Qd &D, double t)
{
    if (t - D.logAt < fl("qdivlog", 30))
        return;
    D.logAt = t;
    int fixed = D.nrep + D.nroll - D.nlast;
    D.nlast = D.nrep + D.nroll;
    std::vector<std::string> div;
    if (host())
    {
        for (auto &[sid, p] : D.pend)
            div.push_back(sid + ":" + (p.why ? *p.why : std::string("waiting")));
    }
    else
    {
        for (auto &sid : D.hpend)
            div.push_back(sid + ":host_missing");
        if (D.roll)
            div.push_back("roll_pend:" + D.roll->sid);
        if (fl("qnohold", 0) != 1)
        {
            auto &Q = SQ();
            size_t held = (Q.rbQueue ? Q.rbQueue->size() : 0) + (Q.csQueue ? Q.csQueue->size() : 0);
            bool hasW = Q.rbWait.has_value() || Q.csWait.has_value();
            double wat = Q.rbWait ? Q.rbWait->at : (Q.csWait ? Q.csWait->at : 0);
            if (held > 0)
                div.push_back(fmt("held_%d:%s_%.0fs", static_cast<int>(held), Q.rbWait ? "rbWait" : "csWait",
                                  hasW ? (t - wat) : 0.0));
            std::optional<long long> hn;
            {
                std::string b = part("B");
                size_t c = b.find(',');
                if (c != std::string::npos && c > 0 && all_digits(b.substr(0, c)))
                {
                    size_t e = c + 1;
                    while (e < b.size() && ldigit(b[e]))
                        ++e;
                    if (e > c + 1)
                        hn = std::atoll(b.substr(c + 1, e - c - 1).c_str());
                }
            }
            int rx = Q.rx;
            if (hn && D.hnLast && held == 0 && *hn - *D.hnLast >= 2 && D.rxLast && rx == *D.rxLast)
            {
                div.push_back(fmt("host_ahead_%lld", *hn - *D.hnLast));
                if (fl("qdivfix", 0) == 1 && t >= Q.gapAt && !Q.rbWait)
                {
                    Q.gapAt = t + 60;
                    Q.csLoads += 1;
                    Q.cuDone = false;
                    log("quest.qdiv act=re_catchup loads=" + std::to_string(Q.csLoads));
                }
            }
            D.hnLast = hn;
            D.rxLast = rx;
        }
    }
    qcDiv(div, t);
    std::sort(div.begin(), div.end());
    std::string jd;
    if (D.myJ && D.peerJ && *D.myJ != "-" && *D.peerJ != "-" && *D.myJ != *D.peerJ)
        jd = fmt(" j_local=%s j_peer=%s", D.myJ->c_str(), D.peerJ->c_str());
    const char *st = !div.empty() ? "diverged" : (fixed > 0 ? "repaired" : "in_sync");
    log(fmt("quest.qdiv_stat state=%s interval_s=%d rep=%d roll=%d peer=%d%s%s", st,
            static_cast<int>(fl("qdivlog", 30)), D.nrep, D.nroll, D.peer ? 1 : 0,
            div.empty() ? "" : (" div=" + lf_q(join(div, ","))).c_str(), jd.c_str()));
}

void qdTick()
{
    if (fl("qdiv", 0) != 1)
        return;
    Qd &D = qdSt();
    double t = now();
    // A world/epoch transition (save reload, level change) moves the quest baseline: a roll still pending
    // belongs to the previous timeline and must not re-arm a reload on the new one.
    const uint64_t epoch = E->localEpoch();
    if (epoch && g_qdEpoch && epoch != g_qdEpoch && D.roll)
    {
        log("quest.qdiv act=roll_drop why=epoch sid=" + lf_q(D.roll->sid));
        D.roll.reset();
        D.rollAt = t;
    }
    if (epoch)
        g_qdEpoch = epoch;
    bool up = E->peer_state() == 1;
    for (int v = 1, NV = nv(); v < NV && !up; ++v)
        up = E->peer_state_v(v) == 1;
    if (!up)
        return;
    if (host())
        qdHost(D, t);
    else
        qdClient(D, t);
    if (t - D.buildAt >= fl("qdivs", 2))
    {
        D.buildAt = t;
        qdBuild(D, t);
    }
    qdLog(D, t);
}

std::string qdOut()
{
    if (fl("qdiv", 0) != 1)
        return "";
    if (!S.qd || now() - S.qd->outAt > 5)
        return "";
    return S.qd->out;
}

std::string qdOutV(int v)
{
    if (v == 0 || nv() == 1)
        return qdOut();
    if (fl("qdiv", 0) != 1 || v < 0 || v >= 4 || v >= nv())
        return "";
    if (!S.qd || now() - S.qd->outAt > 5)
        return "";
    return S.qd->vout[(size_t)v];
}

const char *QLOG = "quest_log.txt";

void qlogLoad()
{
    Qs &Q = S.qs;
    if (Q.logLoaded)
        return;
    Q.logLoaded = true;
    Q.log.clear();
    std::string text;
    if (!E->read(QLOG, text))
        return;
    for (auto &ln : lines(text))
    {
        size_t tab = ln.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= ln.size())
            continue;
        bool okc = true;
        for (size_t i = 0; i < tab; ++i)
            if (!ldigit(ln[i]) && ln[i] != '.')
                okc = false;
        if (!okc)
            continue;
        double tv;
        if (!tonum(ln.substr(0, tab), tv))
            continue;
        Q.log.push_back({tv, ln.substr(tab + 1), false});
    }
    log("quest.log_load ok=1 events=" + std::to_string(Q.log.size()));
}

void qlogRewrite()
{
    std::string s;
    for (auto &x : S.qs.log)
        s += fmt("%.1f\t%s\n", x.t, x.e.c_str());
    E->write(QLOG, s);
}

std::string firstLine(const std::string &text, bool &had)
{
    had = !text.empty();
    size_t n = text.find('\n');
    std::string l = n == std::string::npos ? text : text.substr(0, n);
    if (!l.empty() && l.back() == '\r')
        l.pop_back();
    return l;
}

std::string campId()
{
    Qs &Q = S.qs;
    if (Q.cid)
        return *Q.cid;
    std::string text, v;
    bool had = false;
    if (E->read("quest_log.id", text))
        v = firstLine(text, had);
    bool good = !v.empty();
    for (char c : v)
        if (!lalnum(c))
            good = false;
    if (!good)
    {
        v = fmt("c%llx%04x", static_cast<long long>(E->unix_time()), E->rnd(0, 65535));
        E->write("quest_log.id", v + "\n");
        log("quest.camp_id act=create cid=" + lf_q(v));
    }
    Q.cid = v;
    return v;
}

long long rbGen()
{
    Qs &Q = S.qs;
    if (!Q.gen)
    {
        std::string text;
        double v = 0;
        bool had = false;
        if (E->read("quest_log.gen", text) && tonum(firstLine(text, had), v))
            Q.gen = static_cast<long long>(v);
        else
            Q.gen = 0;
    }
    return *Q.gen;
}

void rbBumpI(const std::string &why)
{
    if (fl("qrollback", 0) != 1 || !host())
        return;
    Qs &Q = S.qs;
    Q.gen = rbGen() + 1;
    E->write("quest_log.gen", std::to_string(*Q.gen) + "\n");
    Q.cu.reset();
    Q.cuN = Q.log.size();
    Q.cuUntil = now() + fl("qrbwindow", 300);
    for (size_t v = 1; v < Q.cuv.size(); ++v)
    {
        Q.cuv[v].cu.reset();
        Q.cuv[v].n = Q.log.size();
        Q.cuv[v].until = now() + fl("qrbwindow", 300);
    }
    log(fmt("quest.rb_bump why=%s gen=%lld events=%d window_s=%d", lf_q(why).c_str(), *Q.gen,
            static_cast<int>(Q.log.size()), static_cast<int>(fl("qrbwindow", 300))));
}

void campRotateI(const std::string &why)
{
    if (!host())
        return;
    Qs &Q = S.qs;
    qlogLoad();
    std::string old = campId();
    size_t n = Q.log.size();
    for (const char *p :
         {"quest_log.txt", "taken.txt", "art_taken.txt", "taken_mine.txt", "stash_ledger.txt", "rw_ledger.txt"})
    {
        if (E->exists(p))
        {
            E->remove(std::string(p) + "." + old);
            E->rename(p, std::string(p) + "." + old);
        }
    }
    if (S.rw)
    {
        S.rw->ledger.clear();
        S.rw->ledLoaded = true;
    }
    S.evHost.reset(static_cast<uint64_t>(rbGen() + 2), 0);
    S.evSynced = false;
    E->remove("quest_log.id");
    Q.cid.reset();
    Q.log.clear();
    Q.logLoaded = true;
    Q.pend.reset();
    Q.cu.reset();
    for (auto &c : Q.cuv)
        c.cu.reset();
    g_qlogBase.reset();
    Q.rbLast.reset();
    Q.rbHits = 0;
    Q.rbCheckAt.reset();
    SQ().rbCheckPending = false;
    std::string nw = campId();
    try
    {
        E->campaign_rotated();
    }
    catch (...)
    {
    }
    log(fmt("quest.camp_rotate why=%s from=%s to=%s events=%d", lf_q(why).c_str(), old.c_str(), nw.c_str(),
            static_cast<int>(n)));
    rbBumpI("new_campaign");
}

void campFlag()
{
    std::string want = E->fls("campaign");
    if (want.empty() || !host())
        return;
    Qs &Q = S.qs;
    if (!Q.campTag)
    {
        std::string text;
        bool had = false;
        Q.campTag = E->read("quest_log.camp", text) ? firstLine(text, had) : std::string();
    }
    if (want == *Q.campTag)
        return;
    campRotateI("flag_campaign:" + want);
    Q.campTag = want;
    E->write("quest_log.camp", want + "\n");
}

void slotFlag()
{
    if (!host() || E->pawn_pc() == 0 || !E->fls("campaign").empty())
        return;
    std::string cur = E->campaign_slot();
    if (cur.empty())
        return;
    Qs &Q = S.qs;
    if (!Q.campSlot)
    {
        std::string text;
        bool had = false;
        Q.campSlot = E->read("quest_log.slot", text) ? firstLine(text, had) : std::string();
    }
    if (Q.campSlot->empty())
    {
        Q.campSlot = cur;
        E->write("quest_log.slot", cur + "\n");
        return;
    }
    if (cur == *Q.campSlot)
        return;
    campRotateI("campaign_slot_changed");
    Q.campSlot = cur;
    E->write("quest_log.slot", cur + "\n");
}

void qpLocalNode(const std::string &sid);
void questFinishedI(const std::string &quest);

static double g_lastEvAt = -1e9;

// True when `e` is already in the quest log inside the state the running world was loaded from. Entries stamped
// later than the world's game clock were rolled back by the load (the log is cut to them a moment later), so they do
// not make a repeat a replay. An unknown clock (<= 0) matches the whole log.
static bool logged_in_loaded_state(const std::vector<LogE> &log, const std::string &e, double gameSecs)
{
    for (const auto &x : log)
        if (x.e == e && (gameSecs <= 0 || x.t <= gameSecs + 1.0))
            return true;
    return false;
}

void questCmd(std::string_view full)
{
    Qs &Q = S.qs;
    auto t = words(full);
    if (!t.empty() && t[0] == "s2q")
        t.erase(t.begin());
    if (t.empty())
    {
        log(nola::LogLevel::Warn, "quest.cmd ok=0 why=invalid_line line=" + lf_q(full));
        return;
    }
    const std::string kind = t[0];
    // The pak no longer ships _S2L/_S2D pick observers: the J/G/W/N node identity is the pick
    // signal, so local reach tracking must run before the client-side forward gate below.
    std::string node;
    if ((kind == "J" || kind == "G") && t.size() >= 5)
        node = t[4];
    else if ((kind == "N" || kind == "W") && t.size() >= 2)
        node = t[1];
    try
    {
        if (kind == "J" && t.size() >= 2)
            E->mq_seen(t[1]);
        if (!node.empty() && node != "-")
        {
            E->mq_seen(node);
            qcReach(node);
            qpLocalNode(node);
        }
        else if ((kind == "X" || kind == "Z" || copyKind(kind)) && t.size() >= 2)
            E->mq_seen(t[1]);
    }
    catch (...)
    {
    }
    if (kind == "L")
    {
        // Legacy schema-1 pak: <sid>_S2L still fires alongside <sid>_S2Q. Count it at most once.
        try
        {
            if (t.size() >= 2)
            {
                qcReach(t[1]);
                qpLocalNode(t[1]);
            }
        }
        catch (...)
        {
        }
        return;
    }
    if (kind == "D")
        return; // retired dialog-pin pickup (#QP removed); ignore stale pak notifications
    if (!host() &&
        (kind == "G" || kind == "J" || kind == "N" || kind == "W" || kind == "X" || kind == "Z" || copyKind(kind)))
        return;
    if (kind == "E")
    {
        try
        {
            evCmd(t);
        }
        catch (...)
        {
        }
        return;
    }
    std::string e;
    bool has = false;
    if ((kind == "J" || kind == "G") && t.size() >= 4)
    {
        e = kind + "," + t[1] + "," + t[2] + "," + t[3] + "," + (t.size() >= 5 ? t[4] : std::string("-"));
        has = true;
    }
    else if ((kind == "N" || kind == "W" || kind == "X" || kind == "Z" || copyKind(kind)) && t.size() >= 2)
    {
        e = kind + "," + t[1];
        has = true;
    }
    if (!has)
    {
        log(nola::LogLevel::Warn, "quest.cmd ok=0 why=invalid_line line=" + lf_q(full));
        return;
    }
    Q.got += 1;
    if (fl("qsync", 0) != 1)
        return;
    if (kind == "W" && t.size() >= 2 && isHubAutoDoorNodeSid(t[1]))
        return;
    if (host() && kind == "H" && t.size() >= 3 && t[2] == "r" && fl("qrearm", 1) != 1)
        return;
    if (host() && (kind == "H" || kind == "Z") && fl("qhzrate", 1) == 1)
    {
        double bt = now();
        if (Q.hzBurst.size() > 64)
        {
            for (auto it = Q.hzBurst.begin(); it != Q.hzBurst.end();)
                it = (bt - it->second.first > 1.0) ? Q.hzBurst.erase(it) : std::next(it);
        }
        auto &b = Q.hzBurst[kind + t[1]];
        if (bt - b.first > 1.0)
            b = {bt, 0};
        b.second += 1;
        if (b.second > 8)
        {
            if (b.second == 9)
                log(nola::LogLevel::Warn, "quest.hz_drop kind=" + kind + " sid=" + lf_q(t[1]) + " why=rate_limit");
            return;
        }
    }
    const bool zk = kind == "Z";
    if (zk && (fl("qhact", 1) != 1 || fl("qlisten", 1) != 1))
        return;
    if (host() && copyKind(kind) && fl("qhostcopy", 1) == 1)
    {
        const bool on = kind == "R" ? fl("qcopyr", 1) == 1 : kind == "V" ? fl("qcopyv", 1) == 1 : fl("qlisten", 1) == 1;
        if (!on)
            return;
    }
    double tnow = now();
    if (!zk)
        g_lastEvAt = tnow;
    if (host() && fl("newgame", 1) == 1 && kind == "G" && t.size() >= 5 &&
        t[4] == "EQ101_P_SetGlobalVariable_CA_Disable_EQ101_False_NewStart")
    {
        double gt = E->game_secs().value_or(0);
        if (gt < fl("newgamesecs", 600) && tnow - (Q.ngAt ? *Q.ngAt : -1e9) > 120)
        {
            Q.ngAt = tnow;
            campRotateI(fmt("new_game_%.0fs", gt));
        }
    }
    // A world load re-runs the stage-start nodes of the loaded quest state. Their events are already in the log (the
    // loaded save holds them), so a repeat inside the boot window is that replay: logging it would push the host kh
    // past the save's and make every client apply the same spawn / item grant twice.
    if (host() && fl("qbootdedupe", 1) == 1 && (kind == "J" || kind == "W"))
    {
        Id addr = E->pawn_pc();
        if (addr && (!Q.dedAddr || addr != *Q.dedAddr))
        {
            Q.dedAddr = addr;
            Q.dedUntil = tnow + fl("qbootwin", 30);
        }
        const double gsNow = E->game_secs().value_or(0);
        if ((!addr || tnow < (Q.dedUntil ? *Q.dedUntil : 0)) && (kind == "J" || gsNow > 0))
        {
            qlogLoad();
            bool dup = logged_in_loaded_state(Q.log, e, gsNow);
            if (!dup && Q.pend)
                for (auto &x : *Q.pend)
                    if (x == e)
                    {
                        dup = true;
                        break;
                    }
            if (dup)
            {
                Q.dedN += 1;
                log("quest.boot_dedupe ev=" + lf_q(e) + " kh=" + std::to_string(Q.log.size()) +
                    " count=" + std::to_string(Q.dedN));
                return;
            }
        }
    }
    if (!zk)
        Q.seq += 1;
    std::string str = zk ? e : std::to_string(Q.seq) + "," + e;
    if (!zk)
        Q.list.push_back({tnow, str});
    if (host())
    {
        qlogLoad();
        double gt = E->game_secs().value_or(0);
        if (gt <= 0 && fl("qbootdedupe", 1) == 1)
        {
            if (!Q.pend)
                Q.pend.emplace();
            Q.pend->push_back(e);
        }
        else
        {
            Q.log.push_back({gt, e, true});
            if (!zk && !Q.list.empty() && Q.list.back().s == str)
                Q.list.back().logSeq = Q.log.size();
            E->append(QLOG, fmt("%.1f\t%s\n", gt, e.c_str()));
        }
        if (kind == "J" && t[2] == "-" && t[3] == "Finish")
        {
            try
            {
                questFinishedI(t[1]);
            }
            catch (...)
            {
            }
        }
    }
    log("quest.host ev=" + lf_q(str));
}

void qlogFlush()
{
    Qs &Q = S.qs;
    if (!host() || !Q.pend || Q.pend->empty())
        return;
    auto gs = E->game_secs();
    if (!gs || *gs <= 0)
        return;
    double gt = *gs;
    qlogLoad();
    std::string s;
    for (auto &x : *Q.pend)
    {
        Q.log.push_back({gt, x, true});
        s += fmt("%.1f\t%s\n", gt, x.c_str());
    }
    E->append(QLOG, s);
    log(fmt("quest.log_flush count=%d game_s=%.1f", static_cast<int>(Q.pend->size()), gt));
    Q.pend.reset();
}

// Drops reward-ledger rows whose quest-log position no longer exists after a log truncation.
void rwLedgerPrune()
{
    if (!S.rw || S.rw->ledger.empty())
        return;
    const size_t before = S.rw->ledger.size();
    S.rw->ledger.erase(std::remove_if(S.rw->ledger.begin(), S.rw->ledger.end(),
                                      [&](const RwLed &l) { return l.logN > S.qs.log.size(); }),
                       S.rw->ledger.end());
    if (S.rw->ledger.size() == before)
        return;
    std::string txt;
    for (const auto &l : S.rw->ledger)
        txt += fmt("%lld\t%zu\t%s\t%lld\t%s\n", l.seq, l.logN, l.q.c_str(), l.dm, l.items.c_str());
    E->write("rw_ledger.txt", txt);
    log(fmt("quest.reward_trunc dropped=%zu log=%zu", before - S.rw->ledger.size(), S.qs.log.size()));
}

// Save kh of a quest log: the seq of its last event the loaded save holds (non-live), 0 when the save holds none.
uint64_t save_kh_of(const std::vector<LogE> &L)
{
    uint64_t kh = 0;
    for (size_t i = 0; i < L.size(); ++i)
        if (!L[i].live)
            kh = static_cast<uint64_t>(i + 1);
    return kh;
}

void questRollback()
{
    if (!host() || fl("qsync", 0) != 1)
        return;
    try
    {
        slotFlag();
    }
    catch (...)
    {
    }
    Qs &Q = S.qs;
    qlogLoad();
    auto gs = E->game_secs();
    if (!gs || *gs <= 0 || (Q.rbLast && *gs <= *Q.rbLast))
    {
        Q.rbLast = gs;
        Q.rbHits = 0;
        return;
    }
    double gt = *gs;
    Q.rbLast = gt;
    if (!g_qlogBase)
        g_qlogBase = gt;
    double base = *g_qlogBase;
    double newest = 0;
    for (auto &x : Q.log)
        if (!x.live && x.t > newest)
            newest = x.t;
    if (Q.log.empty() || newest <= base + 60)
    {
        Q.rbHits = 0;
        SQ().qlOk = true;
        return;
    }
    Q.rbHits += 1;
    if (Q.rbHits < 3)
        return;
    Q.rbHits = 0;
    std::vector<LogE> keep;
    for (auto &x : Q.log)
        if (x.live || x.t <= base)
            keep.push_back(x);
    const size_t keptN = keep.size();
    const size_t droppedN = Q.log.size() - keptN;
    log(fmt("quest.log_trunc why=older_save game_s=%.0f newest_s=%.0f dropped=%d", gt, newest,
            static_cast<int>(droppedN)));
    Q.log = keep;
    qlogRewrite();
    for (auto &e : Q.list)
        e.logSeq = 0;
    rwLedgerPrune();
    Q.cu.reset();
    for (auto &c : Q.cuv)
        c.cu.reset();
    rbBumpI("clock_rewound");
    const s2m_evstream::Host::Snap truncBefore = S.evHost.snapshot();
    S.evHost.truncate(Q.log.size(), static_cast<uint64_t>(std::max<long long>(1, rbGen() + 1)), save_kh_of(Q.log));
    S.evSynced = false;
    const s2m_evstream::Host::Snap truncAfter = S.evHost.snapshot();
    log(s2m_evstream::format_host_event("trunc", -1, truncBefore, truncAfter, false) +
        " kept=" + std::to_string(keptN) + " dropped=" + std::to_string(droppedN));
}

std::string questOutJ()
{
    Qs &Q = S.qs;
    double t = now();
    std::vector<ListE> keep;
    std::vector<std::string> parts;
    for (auto &e : Q.list)
        if (t - e.t < 2)
        {
            keep.push_back(e);
            // Indexed entries carry their host identity as "<seq>@<epoch>:<logSeq>,<event>"; see questIn.
            std::string s = e.s;
            if (e.logSeq > 0)
                s.insert(s.find(','), "@" + std::to_string(S.evHost.epoch) + ":" + std::to_string(e.logSeq));
            parts.push_back(s);
        }
    Q.list = keep;
    if (!parts.empty())
    {
        Q.sent += 1;
        return "#J:" + join(parts, "|");
    }
    return "";
}

// Load `s2c_skip.txt`. Returns false while the overlay file is not available yet, so callers retry instead of
// latching an empty table (which would silently bypass every skip entry for the whole session).

// Hoist the skip table in before the trigger table settles (quest.trig_ready) and before the #S/#Q replay drains in
// tick100_rb(). Client-side: s2c_skip names nodes that must never be started on a Client.

uint32_t haFnv(const std::string &s)
{
    uint32_t h = 2166136261u;
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

void haFold()
{
    Ha &H = S.ha;
    Qs &Q = S.qs;
    qlogLoad();
    bool ok = H.folded <= Q.log.size();
    if (ok && H.folded > 0)
    {
        const LogE &l = Q.log[H.folded - 1];
        ok = l.t == H.sigT && l.e == H.sigE;
    }
    if (!ok)
    {
        H.st.clear();
        H.folded = 0;
        H.ver += 1;
    }
    std::map<std::string, EvRow> *tab = nullptr;
    for (; H.folded < Q.log.size(); ++H.folded)
    {
        const std::string &e = Q.log[H.folded].e;
        if (e.size() > 2 && e[1] == ',' && (e[0] == 'H' || e[0] == 'Z'))
        {
            HaNode &n = H.st[e.substr(2)];
            if (e[0] == 'H')
            {
                n.on = true;
                n.n += 1;
                n.lastIdx = H.folded + 1;
            }
            else
                n.on = false;
            H.ver += 1;
        }
        else if (e.size() > 4 && e[0] == 'J' && e[1] == ',' && e.find(",-,") != std::string::npos)
        {
            auto f = gm(e, ',');
            if (f.size() >= 4 && f[2] == "-" && (f[3] == "Finish" || f[3] == "Fail" || f[3] == "Cancel"))
            {
                if (!tab)
                    tab = evTab();
                if (tab)
                    for (auto &[sid, nd] : H.st)
                    {
                        if (!nd.on)
                            continue;
                        auto it = tab->find(sid);
                        if (it != tab->end() && it->second.q == f[1])
                        {
                            nd.on = false;
                            H.ver += 1;
                        }
                    }
            }
        }
    }
    if (H.folded > 0)
    {
        H.sigT = Q.log[H.folded - 1].t;
        H.sigE = Q.log[H.folded - 1].e;
    }
}

std::string haOut()
{
    if (!host() || fl("qhact", 1) != 1 || fl("qlisten", 1) != 1 || fl("qsync", 0) != 1 || !E->ql_settled())
        return "";
    Ha &H = S.ha;
    haFold();
    if (H.outVer != H.ver)
    {
        H.outVer = H.ver;
        std::vector<std::pair<size_t, std::string>> active;
        const size_t cap = static_cast<size_t>(std::max(1.0, fl("qhmax", 200)));
        for (auto &[sid, nd] : H.st)
        {
            if (!nd.on)
                continue;
            active.emplace_back(nd.lastIdx, fmt("%08x.%d", haFnv(sid), nd.n));
        }
        const size_t on = active.size();
        if (active.size() > cap)
        {
            std::sort(active.begin(), active.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
            active.resize(cap);
        }
        std::vector<std::string> v;
        v.reserve(active.size());
        for (auto &kv : active)
            v.push_back(std::move(kv.second));
        H.out = v.empty() ? std::string("-") : join(v, "|");
        H.cut = on > v.size() ? static_cast<int>(on - v.size()) : 0;
        log(fmt("quest.qh_host active=%d sent=%d cut=%d cap=%d", static_cast<int>(on), static_cast<int>(v.size()),
                H.cut, static_cast<int>(cap)));
    }
    return H.out;
}

bool haKnown(const std::string &sid)
{
    haFold();
    return S.ha.st.count(sid) > 0;
}

int haCount(const std::string &sid)
{
    haFold();
    auto it = S.ha.st.find(sid);
    return it == S.ha.st.end() ? -1 : it->second.n;
}

bool haStale(const std::string &sid, int n)
{
    haFold();
    auto it = S.ha.st.find(sid);
    if (it == S.ha.st.end())
        return false;
    if (!it->second.on)
        return true;
    return n >= 0 && n != it->second.n;
}

void haZ(const std::string &sid)
{
    questCmd("s2q Z " + sid);
}

int haRelayN(const std::string &sid)
{
    if (fl("qhact", 1) != 1 || fl("qhstale", 1) != 1)
        return -1;
    auto it = S.ha.started.find(sid);
    return it == S.ha.started.end() ? -1 : it->second;
}

bool haEchoEnd(const std::string &sid, double t)
{
    if (fl("qhact", 1) != 1)
        return false;
    auto it = S.ha.ended.find(sid);
    if (it == S.ha.ended.end())
        return false;
    bool hit = t - it->second <= fl("qcatchgap", 5);
    S.ha.ended.erase(it);
    return hit;
}

bool qpSkipI(const std::optional<std::string> &sid);

std::string cuServe(std::optional<Cu> &cu, size_t cuN, int v);

std::string catchupOut()
{
    if (!host() || fl("qsync", 0) != 1 || !E->look_ok())
        return "";
    Qs &Q = S.qs;
    double t = now();
    qlogLoad();
    if (!E->ql_settled())
        return "";
    int ps = E->peer_state();
    int sess = E->peer_sessions();
    if ((!Q.cuSession || sess != *Q.cuSession) && ps == 1 && !E->peer_loopback())
    {
        Q.cuSession = sess;
        Q.cuUntil = t + fl("qcatchup", 60);
        Q.cu.reset();
        Q.cuN = Q.log.size();
        std::string nl;
        if (has_part("N", nl))
            Q.cuLoads = nl;
        else
            Q.cuLoads.reset();
    }
    std::string nl;
    bool hasN = has_part("N", nl);
    if (hasN && Q.cuLoads && nl != *Q.cuLoads && ps == 1)
    {
        Q.cuLoads = nl;
        Q.cuUntil = t + fl("qcatchup", 60);
        Q.cu.reset();
        Q.cuN = Q.log.size();
        log("quest.catchup act=reoffer why=client_load loads=" + lf_q(nl));
    }
    else if (hasN && !Q.cuLoads)
        Q.cuLoads = nl;
    if (!Q.cuUntil || t > *Q.cuUntil || (Q.cuN ? *Q.cuN : 0) == 0 || Q.log.empty())
        return "";
    return cuServe(Q.cu, *Q.cuN, -1);
}

bool cuDrop(const std::string &e)
{
    if (e.size() < 2 || e[1] != ',' || fl("qcuflags", 1) != 1)
        return false;
    if (e[0] == 'R')
        return fl("qcopyr", 1) != 1;
    if (e[0] == 'V')
        return fl("qcopyv", 1) != 1;
    if (e[0] == 'H')
        return fl("qlisten", 1) != 1;
    return false;
}

size_t cuLogN()
{
    Qs &Q = S.qs;
    if (fl("qcuflags", 1) != 1 || (fl("qcopyr", 1) == 1 && fl("qcopyv", 1) == 1 && fl("qlisten", 1) == 1))
        return Q.log.size();
    size_t n = 0;
    for (auto &x : Q.log)
        if (!cuDrop(x.e))
            ++n;
    return n;
}

std::string cuServe(std::optional<Cu> &cu, size_t cuN, int v)
{
    Qs &Q = S.qs;
    if (!cu)
    {
        std::vector<std::string> chunks, cur;
        size_t size = 0, kept = 0;
        for (size_t i = 1; i <= Q.log.size(); ++i)
        {
            if (i > cuN)
                break;
            const std::string &e = Q.log[i - 1].e;
            if (cuDrop(e))
                continue;
            ++kept;
            if (size + e.size() + 1 > 1200 && !cur.empty())
            {
                chunks.push_back(join(cur, ";"));
                cur.clear();
                size = 0;
            }
            cur.push_back(e);
            size += e.size() + 1;
        }
        if (!cur.empty())
            chunks.push_back(join(cur, ";"));
        Cu C;
        C.n = kept;
        C.chunks = chunks;
        for (size_t i = 0; i < chunks.size(); ++i)
            C.hashes.push_back(E->look_put("QL" + std::to_string(i + 1) + "~" + chunks[i]));
        cu = C;
        const size_t cut = std::min(cuN, Q.log.size()) - kept;
        log(fmt("quest.catchup act=offer events=%d chunks=%d%s%s", static_cast<int>(C.n),
                static_cast<int>(chunks.size()), v < 0 ? "" : vwho(v).c_str(),
                cut > 0 ? fmt(" omitted=%d", static_cast<int>(cut)).c_str() : ""));
    }
    Cu &C = *cu;
    size_t nc = C.chunks.size();
    if (nc > 0)
    {
        size_t reps = std::min(nc, std::max<size_t>(2, (nc + 14) / 15));
        for (size_t k = 0; k < reps; ++k)
        {
            C.rr = C.rr % nc + 1;
            E->look_put("QL" + std::to_string(C.rr) + "~" + C.chunks[C.rr - 1]);
        }
    }
    const size_t cutN = std::min(cuN, Q.log.size()) - C.n;
    const std::string tag = "#S:" + std::to_string(C.n) + "," + join(C.hashes, ".") +
                            (cutN > 0 ? "," + std::to_string(cutN) : std::string());
    const double t = now();
    const double pulse = fl("qspulse", 0.25);
#ifdef S2M_QUEST_STANDALONE
    const double period = fl("qsperiod", 1.0);
#else
    const double period = fl("qsperiod", 1.2);
#endif
    if (tag != C.txKey || t - C.txPulseAt >= period - 1e-3)
    {
        C.txKey = tag;
        C.txPulseAt = t;
    }
    if (t - C.txPulseAt > pulse + 1e-6)
    {
        ++Q.cuSkip;
        return "";
    }
    ++Q.cuEmit;
    return tag;
}

std::string catchupOutV(int v)
{
    if (v == 0)
        return S.qs.cu0 = catchupOut();
    if (nv() == 1)
        return v > 0 && v < 4 ? S.qs.cu0 : std::string();
    if (!host() || fl("qsync", 0) != 1 || !E->look_ok() || v < 0 || v >= 4 || v >= nv())
        return "";
    Qs &Q = S.qs;
    CuV &C = Q.cuv[(size_t)v];
    double t = now();
    qlogLoad();
    if (!E->ql_settled())
        return "";
    int ps = E->peer_state_v(v);
    int sess = E->peer_sessions_v(v);
    if ((!C.session || sess != *C.session) && ps == 1 && !E->peer_loopback_v(v))
    {
        C.session = sess;
        C.until = t + fl("qcatchup", 60);
        C.cu.reset();
        C.n = Q.log.size();
        std::string nl;
        if (has_partv(v, "N", nl))
            C.loads = nl;
        else
            C.loads.reset();
        log(fmt("quest.catchup act=open why=new_session%s events=%d window_s=%.0f", vwho(v).c_str(),
                static_cast<int>(Q.log.size()), fl("qcatchup", 60)));
    }
    std::string nl;
    bool hasN = has_partv(v, "N", nl);
    if (hasN && C.loads && nl != *C.loads && ps == 1)
    {
        C.loads = nl;
        C.until = t + fl("qcatchup", 60);
        C.cu.reset();
        C.n = Q.log.size();
        log("quest.catchup act=reoffer why=client_load" + vwho(v) + " loads=" + lf_q(nl));
    }
    else if (hasN && !C.loads)
        C.loads = nl;
    if (!C.until || t > *C.until || (C.n ? *C.n : 0) == 0 || Q.log.empty())
        return "";
    return cuServe(C.cu, *C.n, v);
}

std::string rbOut()
{
    if (fl("qrollback", 0) != 1 || !host() || fl("qsync", 0) != 1)
        return "";
    qlogLoad();
    if (!E->ql_settled())
        return "";
    return fmt("#B:%lld,%d,%s", rbGen(), static_cast<int>(cuLogN()), campId().c_str()) + E->n7_b();
}

bool rbReadyI()
{
    auto &Q = SQ();
    if (!Q.rbWait)
        return true;
    auto &W = *Q.rbWait;
    double t = now();
    Id pw = E->pawn_pc();
    if (pw && pw != W.addr && !W.readyAt)
        W.readyAt = t + fl("qrbdelay", 12);
    return W.readyAt.has_value() && t >= *W.readyAt;
}

void rbDoneI(const std::string &why)
{
    auto &Q = SQ();
    if (!Q.rbWait)
        return;
    size_t n = Q.rbQueue ? Q.rbQueue->size() : 0;
    int okN = 0;
    auto &ap = E->applied();
    std::vector<s2m_save::QEv> queue = Q.rbQueue ? *Q.rbQueue : std::vector<s2m_save::QEv>();
    for (auto &qe : queue)
    {
        // Unindexed entries keep the string-count dedupe; indexed ones dedupe on (epoch, seq).
        if (qe.seq == 0 && ap.count(qe.ev) && ap[qe.ev] > 0)
            continue;
        if (s2m_save::ev_covered(Q, qe.ev, qe.ep, qe.seq))
            continue;
        Applied r = questApplyEv(qe.ev, false);
        if (r.ok && r.r == 1)
            ++okN;
        if (r.ok && (r.r == 1 || r.r == -1))
        {
            s2m_save::ev_mark(Q, qe.ev, qe.ep, qe.seq);
            Q.csDirty = true;
            Q.csAt = now();
        }
    }
    log(fmt("quest.rb_done why=%s dt_s=%.0f queued=%d applied=%d", lf_q(why).c_str(), now() - Q.rbWait->at,
            static_cast<int>(n), okN));
    Q.rbWait.reset();
    Q.rbQueue.reset();
}

void rbTick()
{
    if (fl("qsync", 0) != 1)
        return;
    Qs &Q = S.qs;
    double t = now();
    if (host())
    {
        try
        {
            campFlag();
        }
        catch (...)
        {
        }
        try
        {
            slotFlag();
        }
        catch (...)
        {
        }
        // The replay window opens when the world changes, not when the first event happens to arrive.
        if (Id dp = E->pawn_pc(); dp && (!Q.dedAddr || dp != *Q.dedAddr))
        {
            Q.dedAddr = dp;
            Q.dedUntil = t + fl("qbootwin", 30);
        }
        if (fl("qrollback", 0) != 1)
            return;
        Id addr = E->pawn_pc();
        if (!addr)
            return;
        if (!Q.rbAddr)
            Q.rbAddr = addr;
        else if (addr != *Q.rbAddr)
        {
            Q.rbAddr = addr;
            Q.rbCheckAt = t + 12;
        }
        SQ().rbAddrKnown = true;
        SQ().rbCheckPending = Q.rbCheckAt.has_value();
        if (Q.rbCheckAt && t >= *Q.rbCheckAt)
        {
            Q.rbCheckAt.reset();
            SQ().rbCheckPending = false;
            qlogLoad();
            auto gs = E->game_secs();
            double newest = 0;
            for (auto &x : Q.log)
                if (x.t > newest)
                    newest = x.t;
            if (gs && *gs > 0 && newest > *gs + 1)
            {
                double gt = *gs;
                std::vector<LogE> keep;
                for (auto &x : Q.log)
                    if (x.t <= gt)
                        keep.push_back(x);
                log(fmt("quest.log_trunc why=host_new_pawn game_s=%.0f newest_s=%.0f dropped=%d", gt, newest,
                        static_cast<int>(Q.log.size() - keep.size())));
                Q.log = keep;
                qlogRewrite();
                rwLedgerPrune();
                rbBumpI("host_new_pawn");
            }
        }
        return;
    }
    auto &M = SQ();
    if (fl("qrollback", 0) != 1)
    {
        if (M.rbWait)
            rbDoneI("qrollback_off");
        return;
    }
    std::string b = part("B");
    std::optional<long long> g, n;
    {
        size_t c = b.find(',');
        if (c != std::string::npos && c > 0 && all_digits(b.substr(0, c)))
        {
            size_t e = c + 1;
            while (e < b.size() && ldigit(b[e]))
                ++e;
            if (e > c + 1)
            {
                g = std::atoll(b.substr(0, c).c_str());
                n = std::atoll(b.substr(c + 1, e - c - 1).c_str());
            }
        }
    }
    if (g)
    {
        if (!Q.rbSeen)
            Q.rbSeen = *g;
        else if (*g != *Q.rbSeen)
        {
            Q.rbSeen = *g;
            if (fl("qrbmode", 1) != 1 || fl("csave", 0) == 1)
            {
                if (fl("csave", 0) == 1)
                {
                    M.csRb = true;
                    M.cuDone = false;
                }
                log(fmt("quest.rb_skip why=no_reload gen=%lld events=%lld", *g, *n));
            }
            else if (!M.rbWait)
            {
                Id pw = E->pawn_pc();
                try
                {
                    E->cp_flush("before_reload");
                }
                catch (...)
                {
                }
                M.cuDone = false;
                M.seen.clear();
                s2m_save::RbWait W;
                W.at = t;
                W.addr = pw;
                W.n = static_cast<int>(*n);
                M.rbWait = W;
                M.rbQueue.emplace();
                std::string e;
                bool ok = E->load_last_save(e);
                log(fmt("quest.rb_load ok=%d gen=%lld events=%lld%s", ok ? 1 : 0, *g, *n,
                        ok ? "" : (" err=" + lf_q(e)).c_str()));
                if (!ok)
                    rbDoneI("load_last_save_failed");
            }
        }
    }
    {
        std::optional<std::string> bcid;
        auto p = split_keep(b, ',');
        if (p.size() >= 3 && all_digits(p[0]) && all_digits(p[1]))
        {
            std::string w;
            for (char ch : p[2])
            {
                if (!lalnum(ch))
                    break;
                w += ch;
            }
            if (!w.empty())
                bcid = w;
        }
        if (bcid && fl("csave", 0) == 1 && M.apCid && *bcid != *M.apCid)
        {
            auto &ap = E->applied();
            int had = static_cast<int>(ap.size());
            ap.clear();
            SQ().evApplied.clear();
            log(fmt("quest.csave_reset why=campaign_changed from=%s to=%s dropped=%d", M.apCid->c_str(), bcid->c_str(),
                    had));
            M.apCid = *bcid;
            M.csAhead.reset();
            M.csRb = false;
            M.cuDone = false;
            M.csDirty = true;
            M.csAt = now();
        }
    }
    if (M.rbWait)
    {
        auto &W = *M.rbWait;
        if (n)
            W.n = static_cast<int>(*n);
        if (W.n == 0 && rbReadyI())
            rbDoneI("host_log_empty");
        else if (M.rbWait && fl("qnohold", 0) != 1 && W.addr && t - W.at > fl("qrbnl", 30) && E->pawn_pc() == W.addr &&
                 E->pawn_pc() != 0)
            rbDoneI("no_save_loaded_" + num(fl("qrbnl", 30)) + "s");
        else if (M.rbWait && t - W.at > fl("qrbmax", 240))
            rbDoneI("timeout");
    }
}

Qp &qpSt()
{
    if (!S.qp)
        S.qp.emplace();
    return *S.qp;
}

void qpLocalNode(const std::string &sid)
{
    if (fl("qpick", 0) != 1 || host() || sid.empty() || sid == "-")
        return;
    Qp &P = qpSt();
    double tn = now();
    // Only schema-1 paks fold <sid>_S2L beside the folded J/G/W/N of the same node on one tick; the first
    // arrival must win there. A schema-2 pak reports one node per pick, so rapid repeats are real and never folded.
    if (E->nola_pak_schema() < 2 && P.lastSid == sid && tn - P.lastAt < 0.05)
        return;
    P.lastSid = sid;
    P.lastAt = tn;
    auto &e = P.loc[sid];
    e.n += 1;
    e.at = tn;
    log(fmt("quest.qpick act=local_node node=%s count=%d", sid.c_str(), e.n));
}

void qpTick()
{
    if (fl("qpick", 0) != 1)
        return;
    Qp &P = qpSt();
    double t = now();
    if (t - P.pruneAt >= 5)
    {
        P.pruneAt = t;
        for (auto it = P.loc.begin(); it != P.loc.end();)
            it = (it->second.n <= 0 || t - it->second.at > fl("qplkeep", 900)) ? P.loc.erase(it) : std::next(it);
    }
}

std::string qiGive(const std::string &sid, int n, const std::string &why, bool match)
{
    QiTab *T = qiTab();
    if (!T || fl("qigive", 1) != 1)
        return "ok=0 why=qigive_off";
    if (qnHostOwns(sid))
        return "ok=0 why=host_quest_pickup";
    Id pw = E->pawn();
    if (!pw)
        return "ok=0 why=no_pawn";
    auto it = T->S.find(sid);
    int need = it != T->S.end() ? it->second : 1;
    int have = qiCount(pw, sid);
    int give = match ? (std::min(n, need) - have) : std::min(n, need - have);
    if (give <= 0)
        return fmt("ok=1 why=already_have have=%d need=%d", have, need);
    std::string e;
    bool ok = E->give(sid, give, e);
    int after = qiCount(pw, sid);
    return fmt("ok=%d have=%d after=%d req=%d need=%d via=%s%s", ok ? 1 : 0, have, after, give, need, lf_q(why).c_str(),
               ok ? "" : (" err=" + lf_q(e)).c_str());
}

template <class T> void hotIn(T &X, const char *name, double t)
{
    if (X.hotIn)
        return;
    X.hotIn = true;
    auto k = x0::hot::logic::unpack(x0::hot::logic::take(name));
    if (!k.ok)
        return;
    X.seq = std::max(X.seq, k.seq);
    for (auto &s : k.keys)
        X.seen[s] = t;
    log(fmt("quest.hot_in name=%s seq=%lld keys=%d", name, X.seq, static_cast<int>(k.keys.size())));
}

template <class T> void hotOut(T &X, const char *name)
{
    std::string p = x0::hot::logic::pack(X.seq, x0::hot::logic::keys_of(X.seen));
    if (!x0::hot::logic::keep(name, p))
        log(nola::LogLevel::Warn,
            fmt("quest.hot_out ok=0 why=over_limit name=%s bytes=%d", name, static_cast<int>(p.size())));
}

void qixIn(Qi &Q)
{
    bool ok = false;
    auto x = x0::hot::logic::qix_unpack(x0::hot::logic::take("QIX"), ok);
    if (!ok)
        return;
    Q.based = x.based;
    for (auto &[sid, at, n] : x.sent)
        Q.sent[sid] = {at, n};
    for (auto &[e, has, t] : x.out)
        Q.out.push_back({e, has ? std::optional<double>(t) : std::nullopt});
    log(fmt("quest.hot_in name=QIX based=%d sent=%d queued=%d", Q.based ? 1 : 0, static_cast<int>(x.sent.size()),
            static_cast<int>(x.out.size())));
}

void qixOut(Qi &Q)
{
    x0::hot::logic::QiX x;
    x.based = Q.based;
    for (auto &[sid, s] : Q.sent)
        x.sent.emplace_back(sid, s.at, s.n);
    for (auto &o : Q.out)
        x.out.emplace_back(o.e, o.untilT.has_value(), o.untilT.value_or(0.0));
    std::string p = x0::hot::logic::qix_pack(x);
    if (!x0::hot::logic::keep("QIX", p))
        log(nola::LogLevel::Warn,
            fmt("quest.hot_out ok=0 why=over_limit name=QIX bytes=%d", static_cast<int>(p.size())));
}

DeadRes qgDead(Id pw, bool rebase)
{
    DeadRes r;
    try
    {
        r = E->qg_dead(pw, rebase);
    }
    catch (...)
    {
        return DeadRes{};
    }
    Qi &Q = S.qi;
    if (r.drop_pending)
        Q.pend.clear();
    if (r.rebase)
    {
        Q.based = false;
        Q.bn = 0;
        Q.sent.clear();
        Q.pend.clear();
    }
    return r;
}

void qiFwd(Qi &Q, const std::string &sid, int n, int v, const char *what)
{
    Q.seq += 1;
    Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
    log(fmt("quest.qi_fwd mode=%s sid=%s n=%d pid=%d seq=%lld", what, sid.c_str(), n, E->view_pid(v), Q.seq));
}

void qmApply(QiTab &T, Qi &Q, const std::string &sid, int tc, const std::string &seq, double t)
{
    Id pw = E->pawn();
    if (!pw)
        return;
    if (qnHostOwns(sid))
    {
        log(fmt("quest.qimirror act=skip why=host_quest_pickup sid=%s seq=%s", sid.c_str(), seq.c_str()));
        return;
    }
    if (qiNotQuest(sid))
    {
        // Base kit, weapons and equipment are never copied or removed, whatever target a peer sends.
        Q.pend.erase(sid);
        Q.re.erase(sid);
        log(fmt("quest.qimirror act=skip why=base_kit sid=%s target=%d seq=%s", sid.c_str(), tc, seq.c_str()));
        return;
    }
    int have = qiCount(pw, sid);
    // A copy the shared-pickup ledger granted this peer counts toward the target whoever computed it.
    const int held = E->share_held(sid, have);
    if (held > tc)
    {
        log(fmt("quest.qimirror act=keep why=shared_grant sid=%s target=%d held=%d have=%d seq=%s", sid.c_str(), tc,
                held, have, seq.c_str()));
        tc = s2m_quest_share::mirror_target(tc, held);
    }
    Q.pend.erase(sid);
    Q.re.erase(sid);
    Q.hold[sid] = t + 2 * fl("qmset", 3);
    std::string r;
    bool okApply = false;
    if (tc == have)
    {
        r = "act=noop";
        okApply = true;
    }
    else if (tc > have)
    {
        std::string e;
        bool ok = E->give(sid, tc - have, e);
        okApply = ok;
        r = fmt("act=give ok=%d delta=%d%s", ok ? 1 : 0, tc - have, ok ? "" : (" err=" + lf_q(e)).c_str());
    }
    else if (host() && fl("qmrmhost", 0) != 1)
    {
        Q.sent[sid] = {t, have};
        Q.hold.erase(sid);
        log(fmt("quest.qimirror act=skip why=qmrmhost_off sid=%s target=%d have=%d seq=%s", sid.c_str(), tc, have,
                seq.c_str()));
        return;
    }
    else
    {
        int need = have - tc;
        int done = 0;
        if (fl("qinatrm", 1) == 1 && E->nat_rm(pw, sid, need, done) && done >= need)
        {
            okApply = true;
            r = fmt("act=nat_rm ok=1 removed=%d", done);
        }
        else if (T.norm.count(sid))
        {
            Q.sent[sid] = {t, have};
            Q.hold.erase(sid);
            log(fmt("quest.qimirror act=skip why=no_rm_node sid=%s target=%d have=%d seq=%s", sid.c_str(), tc, have,
                    seq.c_str()));
            return;
        }
        else
        {
            std::string e;
            bool ok = aaCall("XStartQuestNodeBySID", "S2QI_" + sid, e);
            okApply = ok;
            if (ok && tc > 0)
                Q.re[sid] = {tc, t + fl("qmre", 1)};
            r = fmt("act=s2qi_rm ok=%d%s%s", ok ? 1 : 0, ok ? "" : (" err=" + lf_q(e)).c_str(),
                    (ok && tc > 0) ? fmt(" regive=%d", tc).c_str() : "");
        }
    }
    Q.sent[sid] = {t, okApply ? tc : have};
    if (!okApply)
        Q.hold.erase(sid);
    log(fmt("quest.qimirror %s sid=%s target=%d have=%d seq=%s", r.c_str(), sid.c_str(), tc, have, seq.c_str()));
}

bool qmLoad(Qi &Q, Id pw, double t)
{
    Id a = pw;
    if (!Q.pAddr)
    {
        Q.pAddr = a;
        return false;
    }
    if (a != *Q.pAddr)
    {
        Q.pAddr = a;
        std::map<std::string, int> agr;
        int n = 0;
        if (!host() && E->n7_idle() && fl("qmagr", 0) == 1)
        {
            for (auto &[sid, s] : Q.sent)
                if (s.n > 0)
                {
                    agr[sid] = s.n;
                    ++n;
                }
        }
        Q.agr = agr;
        Q.based = false;
        Q.bn = 0;
        Q.sent.clear();
        Q.pend.clear();
        Q.hold.clear();
        Q.re.clear();
        Q.ldWait = t + fl("qmloadw", 8);
        Q.ldN += 1;
        log(fmt("quest.qmload act=new_pawn load=%d wait_s=%.0f restore=%d", Q.ldN, fl("qmloadw", 8), n));
    }
    if (Q.ldWait)
    {
        if (t < *Q.ldWait)
            return true;
        Q.ldWait.reset();
    }
    return false;
}

int qmTop(Qi &Q, const std::string &sid, int n, double t)
{
    auto it = Q.agr.find(sid);
    if (it == Q.agr.end())
        return n;
    int want = it->second;
    Q.agr.erase(it);
    if (n >= want)
        return n;
    std::string e;
    bool ok = E->give(sid, want - n, e);
    Q.hold[sid] = t + 2 * fl("qmset", 3);
    log(fmt("quest.qmload act=restore ok=%d sid=%s from=%d to=%d%s", ok ? 1 : 0, sid.c_str(), n, want,
            ok ? "" : (" err=" + lf_q(e)).c_str()));
    return ok ? want : n;
}

struct QiSnap
{
    Id pw = 0;
    std::map<std::string, int> nat;
    bool has = false;
    explicit QiSnap(Id p) : pw(p)
    {
        if (pw)
            has = E->inv_counts(pw, nat);
    }
    int get(const std::string &sid) const
    {
        if (!has)
            return qiCount(pw, sid);
        auto it = nat.find(sid);
        return it != nat.end() ? it->second : 0;
    }
};

bool parseQiAuth(const std::string &ent, uint64_t &ver, std::map<std::string, int> &inv)
{
    if (ent.size() < 3 || ent[0] != 'v' || ent[1] != ',')
        return false;
    size_t sc = ent.find(';', 2);
    if (sc == std::string::npos)
        return false;
    std::string vs = ent.substr(2, sc - 2);
    if (!all_digits(vs))
        return false;
    ver = std::strtoull(vs.c_str(), nullptr, 10);
    inv.clear();
    for (const auto &kv : gm(ent.substr(sc + 1), ','))
    {
        size_t eq = kv.find('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 >= kv.size())
            continue;
        std::string sid = kv.substr(0, eq), ns = kv.substr(eq + 1);
        if (!all_digits(ns))
            continue;
        int n = std::atoi(ns.c_str());
        if (n > 0)
            inv[sid] = n;
    }
    return true;
}

bool parseQiClaim(const std::string &ent, std::string &seq, std::string &sid, int &n)
{
    if (ent.size() < 5 || ent[0] != 'c' || ent[1] != ',')
        return false;
    std::string ns;
    if (!parse3(ent.substr(2), seq, sid, ns))
        return false;
    n = std::atoi(ns.c_str());
    return n > 0;
}

void qmTick(QiTab &T, Qi &Q, double t)
{
    double set = fl("qmset", 3);
    const bool authMode = fl("qihostauth", 0) == 1;
    int NV = nv();
    if (authMode)
    {
        int sess = E->peer_sessions();
        if (Q.authSess != sess)
        {
            Q.authSess = sess;
            if (!host())
                Q.authVer = 0;
        }
    }
    for (int v = 0; v < NV; ++v)
        for (auto &ent : gm(partv(v, "QI"), '|'))
        {
            if (authMode && !host() && ent.size() >= 3 && ent[0] == 'v' && ent[1] == ',')
            {
                uint64_t ver = 0;
                std::map<std::string, int> hinv;
                if (parseQiAuth(ent, ver, hinv) && ver != Q.authVer)
                {
                    Id pw = E->pawn();
                    if (pw && !qgDead(pw, false).skip)
                    {
                        QiSnap snap(pw);
                        std::set<std::string> keys;
                        for (auto it = hinv.begin(); it != hinv.end();)
                            it = qiNotQuest(it->first) ? hinv.erase(it) : std::next(it);
                        for (const auto &kv : hinv)
                        {
                            keys.insert(kv.first);
                            if (!T.S.count(kv.first))
                                T.set_S(kv.first, std::max(1, kv.second));
                        }
                        if (snap.has)
                        {
                            for (const auto &kv : snap.nat)
                                if (kv.second > 0 && T.S.count(kv.first))
                                    keys.insert(kv.first);
                        }
                        for (const auto &kv : Q.sent)
                            if (kv.second.n > 0)
                                keys.insert(kv.first);
                        for (const auto &sid : keys)
                        {
                            int want = hinv.count(sid) ? hinv[sid] : 0;
                            int have = snap.get(sid);
                            if (have != want)
                                qmApply(T, Q, sid, want, "v" + std::to_string(ver), t);
                            else
                                Q.sent[sid] = {t, have};
                        }
                        Q.authVer = ver;
                        Q.authInv = std::move(hinv);
                    }
                }
                continue;
            }
            std::string sk = vpfx(v) + ent;
            if (Q.seen.count(sk))
                continue;
            Q.seen[sk] = t;
            std::string seq, sid, n;
            int cnt = 0;
            if (authMode && host() && parseQiClaim(ent, seq, sid, cnt))
            {
                if (qiNotQuest(sid))
                {
                    log(fmt("quest.qimirror act=skip why=base_kit sid=%s seq=c%s", sid.c_str(), seq.c_str()));
                    continue;
                }
                if (!T.S.count(sid))
                    T.set_S(sid, std::max(1, cnt));
                Id pw = E->pawn();
                int have = pw ? qiCount(pw, sid) : 0;
                if (cnt > have)
                    qmApply(T, Q, sid, cnt, "c" + seq, t);
                continue;
            }
            if (parse3(ent, seq, sid, n) && T.S.count(sid))
            {
                int target = std::atoi(n.c_str());
                if (authMode && !host())
                    continue;
                int had = NV > 1 && E->pawn() ? qiCount(E->pawn(), sid) : 0;
                qmApply(T, Q, sid, target, seq, t);
                if (NV > 1 && !authMode && E->pawn() && had != target)
                    qiFwd(Q, sid, target, v, "qimirror");
            }
            else if (parse3(ent, seq, sid, n))
                log("quest.qimirror act=skip why=not_listed raw=" + lf_q(ent));
        }
    for (auto it = Q.seen.begin(); it != Q.seen.end();)
        it = t - it->second > 60 ? Q.seen.erase(it) : std::next(it);
    for (auto it = Q.re.begin(); it != Q.re.end();)
    {
        if (t >= it->second.at)
        {
            std::string sid = it->first, e;
            int n = it->second.n;
            it = Q.re.erase(it);
            bool ok = E->give(sid, n, e);
            log(fmt("quest.qimirror act=regive ok=%d sid=%s n=%d", ok ? 1 : 0, sid.c_str(), n));
        }
        else
            ++it;
    }
    if (t < Q.at)
        return;
    Q.at = t + fl("qisec", 0.5);
    Id pw = E->pawn();
    if (!pw)
        return;
    if (fl("qmload", 1) == 1 && qmLoad(Q, pw, t))
        return;
    if (qgDead(pw, true).skip)
        return;
    size_t nL = T.list.size();
    if (nL == 0)
        return;
    if (fl("qilivebit", 1) == 1)
    {
        std::vector<std::string> liveQ;
        if (E->nat_quest_sids(pw, liveQ))
            for (const auto &s : liveQ)
                if (!T.S.count(s) && !qiNotQuest(s))
                {
                    T.set_S(s, 1);
                    T.list.push_back(s);
                    nL = T.list.size();
                }
    }
    QiSnap snap(pw);
    std::set<std::string> look;
    std::vector<std::string> order;
    auto add = [&](const std::string &sid) {
        if (look.insert(sid).second)
            order.push_back(sid);
    };
    if (snap.has)
    {
        if (!Q.based)
        {
            for (const auto &[sid, cnt] : snap.nat)
            {
                if (!T.S.count(sid))
                    continue;
                int n = cnt;
                if (Q.agr.count(sid))
                {
                    n = qmTop(Q, sid, n, t);
                    snap.nat[sid] = n;
                }
                if (n > 0)
                    Q.sent[sid] = {t, n};
            }
            for (auto it = Q.agr.begin(); it != Q.agr.end();)
            {
                std::string sid = it->first;
                ++it;
                if (!T.S.count(sid))
                    continue;
                int n = qmTop(Q, sid, 0, t);
                if (n > 0)
                {
                    snap.nat[sid] = n;
                    Q.sent[sid] = {t, n};
                }
            }
            Q.bn = static_cast<int>(nL);
            Q.based = true;
            log("quest.qimirror act=base_ready native=1 items=" + std::to_string(nL));
        }
        else
        {
            for (const auto &[sid, cnt] : snap.nat)
                if (cnt > 0 && T.S.count(sid))
                    add(sid);
        }
    }
    else
    {
        size_t lim = std::min(static_cast<size_t>(std::max(0.0, fl("qiper", 80))), nL);
        for (size_t k = 0; k < lim; ++k)
        {
            Q.i = Q.i % nL + 1;
            const std::string &sid = T.list[Q.i - 1];
            if (!Q.based)
            {
                int n = snap.get(sid);
                if (Q.agr.count(sid))
                {
                    n = qmTop(Q, sid, n, t);
                    if (snap.has)
                        snap.nat[sid] = n;
                }
                if (n > 0)
                    Q.sent[sid] = {t, n};
                Q.bn += 1;
                if (static_cast<size_t>(Q.bn) >= nL)
                {
                    Q.based = true;
                    log("quest.qimirror act=base_ready native=0 items=" + std::to_string(nL));
                }
            }
            else
                add(sid);
        }
    }
    if (!Q.based)
        return;
    for (auto &[sid, s] : Q.sent)
        if (s.n > 0)
            add(sid);
    for (auto &[sid, p] : Q.pend)
        add(sid);
    for (auto &sid : order)
    {
        int n = snap.get(sid);
        auto si = Q.sent.find(sid);
        int base = si != Q.sent.end() ? si->second.n : 0;
        auto h = Q.hold.find(sid);
        if ((h != Q.hold.end() && h->second > t) || Q.re.count(sid))
        {
        }
        else if (n != base)
        {
            auto p = Q.pend.find(sid);
            if (p == Q.pend.end() || p->second.n != n)
                Q.pend[sid] = {n, t};
            else if (t - p->second.at >= set)
            {
                Q.pend.erase(p);
                Q.sent[sid] = {t, n};
                if (authMode)
                {
                    if (!host())
                    {
                        int hKnown = Q.authInv.count(sid) ? Q.authInv[sid] : 0;
                        const int claim = s2m_quest_share::claim_count(n, E->share_held(sid, n), hKnown);
                        if (claim > hKnown)
                        {
                            Q.seq += 1;
                            Q.out.push_back(
                                {"c," + std::to_string(Q.seq) + "," + sid + "," + std::to_string(claim), std::nullopt});
                            log(fmt("quest.qimirror act=claim sid=%s n=%d seq=%lld", sid.c_str(), claim, Q.seq));
                        }
                    }
                }
                else
                {
                    Q.seq += 1;
                    Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
                    log(fmt("quest.qimirror act=tx sid=%s from=%d to=%d settle_s=%.0f seq=%lld", sid.c_str(), base, n,
                            set, Q.seq));
                }
            }
        }
        else if (Q.pend.count(sid))
        {
            Q.pend.erase(sid);
            log(fmt("quest.qimirror act=revert sid=%s n=%d settle_s=%.0f", sid.c_str(), n, set));
        }
    }
    if (authMode && host())
    {
        std::map<std::string, int> cur;
        if (snap.has)
        {
            for (const auto &[sid, cnt] : snap.nat)
                if (cnt > 0 && T.S.count(sid) && !qiNotQuest(sid))
                    cur[sid] = cnt;
        }
        else
        {
            for (const auto &[sid, s] : Q.sent)
                if (s.n > 0)
                    cur[sid] = s.n;
        }
        if (Q.authVer == 0 || cur != Q.authInv)
        {
            Q.authInv = std::move(cur);
            Q.authVer += 1;
            std::string s = "v," + std::to_string(Q.authVer) + ";";
            bool first = true;
            for (const auto &kv : Q.authInv)
            {
                if (!first)
                    s.push_back(',');
                first = false;
                s += kv.first + "=" + std::to_string(kv.second);
            }
            Q.authOut = std::move(s);
        }
    }
}

void ldQi(QiTab &T, Qi &Q, double t)
{
    if (fl("qimirror", 0) == 1)
    {
        qmTick(T, Q, t);
        return;
    }
    int NV = nv();
    for (int v = 0; v < NV; ++v)
        for (auto &ent : gm(partv(v, "QI"), '|'))
        {
            std::string sk = vpfx(v) + ent;
            if (Q.seen.count(sk))
                continue;
            Q.seen[sk] = t;
            std::string seq, sid, ns;
            if (parse3(ent, seq, sid, ns) && T.S.count(sid))
            {
                if (qnHostOwns(sid))
                {
                    log(fmt("quest.qi_copy act=skip why=host_quest_pickup sid=%s seq=%s", sid.c_str(), seq.c_str()));
                    continue;
                }
                int n = std::atoi(ns.c_str());
                int had = NV > 1 && E->pawn() ? qiCount(E->pawn(), sid) : 0;
                std::string r = qiGive(sid, n, "peer_copy", true);
                int c = qiCount(E->pawn(), sid);
                Q.sent[sid] = {t, std::max(c, std::min(n, T.S[sid]))};
                log(fmt("quest.qi_copy act=rx sid=%s n=%d seq=%s%s %s", sid.c_str(), n, seq.c_str(), vwho(v).c_str(),
                        r.c_str()));
                if (NV > 1 && n > had)
                    qiFwd(Q, sid, n, v, "lead");
            }
            else if (parse3(ent, seq, sid, ns))
                log("quest.qi_copy act=skip why=not_listed raw=" + lf_q(ent));
        }
    for (auto it = Q.seen.begin(); it != Q.seen.end();)
        it = t - it->second > 60 ? Q.seen.erase(it) : std::next(it);
    if (t < Q.at)
        return;
    Q.at = t + fl("qisec", 0.5);
    Id pw = E->pawn();
    if (!pw)
        return;
    if (qgDead(pw, true).skip)
        return;
    size_t nL = T.list.size();
    if (nL == 0)
        return;
    QiSnap snap(pw);
    size_t lim = std::min(static_cast<size_t>(std::max(0.0, fl("qiper", 80))), nL);
    for (size_t k = 0; k < lim; ++k)
    {
        Q.i = Q.i % nL + 1;
        const std::string &sid = T.list[Q.i - 1];
        int n = snap.get(sid);
        auto si = Q.sent.find(sid);
        if (!Q.based)
        {
            if (n > 0)
                Q.sent[sid] = {t, n};
            Q.bn += 1;
            if (static_cast<size_t>(Q.bn) >= nL)
            {
                Q.based = true;
                log("quest.qi_copy act=base_ready items=" + std::to_string(nL));
            }
        }
        else if (n > (si != Q.sent.end() ? si->second.n : 0))
        {
            Q.sent[sid] = {t, n};
            Q.seq += 1;
            Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
            log(fmt("quest.qi_copy act=tx sid=%s n=%d seq=%lld", sid.c_str(), n, Q.seq));
        }
        else if (si != Q.sent.end() && n < si->second.n)
            si->second.n = n;
    }
}

void qiTickRun()
{
    if (fl("qitem", 0) != 1 && fl("lead", 0) != 1)
        return;
    QiTab *T = qiTab();
    if (!T)
        return;
    Qi &Q = S.qi;
    double t = now();
    if (fl("lead", 0) == 1)
    {
        ldQi(*T, Q, t);
        return;
    }
    if (host())
    {
        for (int v = 0, NV = nv(); v < NV; ++v)
            for (auto &ent : gm(partv(v, "QI"), '|'))
            {
                std::string sk = vpfx(v) + ent;
                if (Q.seen.count(sk))
                    continue;
                Q.seen[sk] = t;
                std::string seq, sid, n;
                if (parse3(ent, seq, sid, n) && T->S.count(sid))
                    log(fmt("quest.qitem act=rx sid=%s n=%s seq=%s%s %s", sid.c_str(), n.c_str(), seq.c_str(),
                            vwho(v).c_str(), qiGive(sid, std::atoi(n.c_str()), "client_relay", false).c_str()));
                else if (parse3(ent, seq, sid, n))
                    log("quest.qitem act=skip why=not_listed raw=" + lf_q(ent));
            }
        for (auto it = Q.seen.begin(); it != Q.seen.end();)
            it = t - it->second > 60 ? Q.seen.erase(it) : std::next(it);
        return;
    }
    if (t < Q.at)
        return;
    Q.at = t + fl("qisec", 0.5);
    Id pw = E->pawn();
    if (!pw)
        return;
    if (qgDead(pw, false).skip)
        return;
    size_t nL = T->list.size();
    if (nL == 0)
        return;
    size_t lim = std::min(static_cast<size_t>(std::max(0.0, fl("qiper", 80))), nL);
    QiSnap snap(pw);
    for (size_t k = 0; k < lim; ++k)
    {
        Q.i = Q.i % nL + 1;
        const std::string &sid = T->list[Q.i - 1];
        int n = snap.get(sid);
        auto si = Q.sent.find(sid);
        if (n > 0)
        {
            bool had = si != Q.sent.end();
            if (!had || t - si->second.at > fl("qire", 20) || n > si->second.n)
            {
                Q.sent[sid] = {t, n};
                Q.seq += 1;
                Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
                std::string rm = "rm=off";
                if (fl("qirm", 1) == 1)
                {
                    int done = 0;
                    if (fl("qinatrm", 1) == 1 && E->nat_rm(pw, sid, n, done) && done >= n)
                        rm = fmt("rm=nat_rm removed=%d", done);
                    else if (T->norm.count(sid))
                        rm = "rm=no_node";
                    else
                    {
                        std::string e;
                        bool ok = aaCall("XStartQuestNodeBySID", "S2QI_" + sid, e);
                        rm = fmt("rm=s2qi ok=%d%s", ok ? 1 : 0, ok ? "" : (" err=" + lf_q(e)).c_str());
                    }
                }
                else if (T->norm.count(sid))
                    rm = "rm=no_node";
                log(fmt("quest.qitem act=tx sid=%s n=%d seq=%lld repeat=%d %s", sid.c_str(), n, Q.seq, had ? 1 : 0,
                        rm.c_str()));
            }
        }
        else if (si != Q.sent.end() && si->second.n > 0)
        {
            log(fmt("quest.qitem act=gone sid=%s dt_s=%.1f", sid.c_str(), t - si->second.at));
            si->second.n = 0;
        }
    }
}

void qiTick()
{
    bool first = !S.qi.hotIn;
    hotIn(S.qi, "QI", now());
    if (first)
        qixIn(S.qi);
    qiTickRun();
}

std::string qiOut()
{
    if (fl("lead", 0) != 1 && (fl("qitem", 0) != 1 || host()))
        return "";
    Qi &Q = S.qi;
    double t = now();
    std::vector<QiOut> keep;
    std::vector<std::string> r;
    if (host() && fl("qihostauth", 0) == 1 && !Q.authOut.empty())
        r.push_back(Q.authOut);
    for (auto &o : Q.out)
    {
        if (r.size() < 8 && !o.untilT)
            o.untilT = t + fl("resend", 4);
        if (!o.untilT)
            keep.push_back(o);
        else if (t < *o.untilT)
        {
            keep.push_back(o);
            r.push_back(o.e);
        }
    }
    Q.out = keep;
    return r.empty() ? std::string() : "#QI:" + join(r, "|");
}

QdrTab *qdrTab()
{
    if (S.qdrLoaded != 0)
        return S.qdrLoaded > 0 ? &S.qdrt : nullptr;
    S.qdrLoaded = -1;
    std::string text, err;
    std::vector<D1Row> rows;
    if (!E->data("s2u_qdrop.tsv", text))
        err = "not_found";
    else if (!d1_parse(text, rows, err))
    {
    }
    QdrTab T;
    std::set<std::string> ids;
    bool hasD = false;
    if (err.empty())
        for (auto &r : rows)
            if (r.key.size() >= 2 && r.key[0] == "D")
            {
                ids.insert(r.key[1]);
                hasD = true;
            }
    if (err.empty() && !hasD)
        err = "missing_D";
    if (!err.empty())
    {
        log(nola::LogLevel::Warn, "quest.qdrop_load ok=0 file=s2u_qdrop.tsv err=" + lf_q(err));
        return nullptr;
    }
    T.list.assign(ids.begin(), ids.end());
    S.qdrt = std::move(T);
    S.qdrLoaded = 1;
    log(fmt("quest.qdrop_load ok=1 items=%d", static_cast<int>(S.qdrt.list.size())));
    return &S.qdrt;
}

std::pair<int, int> qdrSet(Qdh &Q, bool onv)
{
    int n = 0, okN = 0;
    bool aa = E->aa_present();
    for (auto &[sid, c] : Q.held)
    {
        ++n;
        std::string e;
        if (aa && E->aa("XStartQuestNodeBySID", (onv ? "S2QD0_" : "S2QD1_") + sid, e) == call_ok)
            ++okN;
    }
    return {okN, n};
}

void qdrEnd(Qdh &Q, const std::string &why)
{
    if (Q.st && (*Q.st == "drop" || *Q.st == "win"))
    {
        auto [okN, n] = qdrSet(Q, false);
        log(fmt("quest.qdrop act=end why=%s restored=%d total=%d", lf_q(why).c_str(), okN, n));
    }
    else
        log("quest.qdrop act=cancel why=" + lf_q(why));
    Q.st.reset();
    Q.held.clear();
    Q.needUp = E->key_d();
}

void qdrRun(Qdh &Q)
{
    QdrTab *T = qdrTab();
    if (!T)
        return;
    if (!g_qdropKey)
    {
        g_qdropKey = E->bind_d();
        log("quest.qdrop act=bind_key key=D res=" + lf_q(*g_qdropKey));
    }
    double t = now();
    Id addr = E->pawn();
    if (Q.st && (!Q.addr || addr != *Q.addr))
    {
        if (!addr)
            return;
        qdrEnd(Q, "new_pawn");
        return;
    }
    if (!addr)
        return;
    std::optional<double> kAt = S.qdrKeyAt;
    if (!Q.st)
    {
        if (Q.needUp)
        {
            if (E->key_d())
            {
                Q.used = kAt;
                return;
            }
            Q.needUp = false;
        }
        if (!kAt || (Q.used && *kAt == *Q.used))
            return;
        Q.used = kAt;
        if (t - *kAt > 0.5)
            return;
        if (!E->inv_open())
            return;
        Id hv = E->hovered();
        if (!hv)
            return;
        std::map<std::string, int> held;
        int nh = 0;
        QiSnap snap(addr);
        for (auto &sid : T->list)
        {
            int n = snap.get(sid);
            if (n > 0)
            {
                held[sid] = n;
                ++nh;
            }
        }
        if (nh == 0)
            return;
        Q.st = "hold";
        Q.t0 = *kAt;
        Q.hv = hv;
        Q.held = held;
        Q.addr = addr;
        Q.n += 1;
        try
        {
            E->qf_arm("qdrop");
        }
        catch (...)
        {
        }
        return;
    }
    Q.used = kAt;
    bool w = E->inv_open();
    if (*Q.st == "hold")
    {
        if (!E->key_d())
        {
            qdrEnd(Q, fmt("key_up_early_%dms", static_cast<int>(fl("qdrophold", 1000))));
            return;
        }
        if (!w || E->hovered() != Q.hv)
        {
            qdrEnd(Q, "inv_closed_or_hover_changed");
            return;
        }
        if ((t - Q.t0) * 1000 < fl("qdrophold", 1000))
            return;
        auto [okN, n] = qdrSet(Q, true);
        Q.st = "drop";
        Q.callAt = t + 0.1;
        Q.chkEnd.reset();
        Q.capT = t + fl("qdropwin", 4) + 10;
        Q.via = "?";
        log(fmt("quest.qdrop act=unlock n=%d unlocked=%d total=%d", Q.n, okN, n));
        return;
    }
    {
        QiSnap snap(addr);
        for (auto &[sid, n0] : Q.held)
        {
            int n = snap.get(sid);
            if (n < n0)
            {
                Q.drops += 1;
                std::string why = fmt("dropped:%s:%d->%d:#%d:%s", sid.c_str(), n0, n, Q.drops, Q.via.c_str());
                qdrEnd(Q, why);
                return;
            }
        }
    }
    if (!w)
    {
        qdrEnd(Q, "inv_closed");
        return;
    }
    if (t >= Q.capT)
    {
        qdrEnd(Q, "timeout");
        return;
    }
    if (*Q.st == "drop")
    {
        if (Q.callAt && t >= *Q.callAt)
        {
            Q.callAt.reset();
            Q.chkEnd = t + 0.6;
            double fnI = fl("qdropfn", 1);
            const char *fn = fnI == 1 ? "UIInventoryDropItem" : (fnI == 2 ? "OnDropItemHoldTriggered" : nullptr);
            if (!fn)
            {
                Q.chkEnd = t;
                return;
            }
            if (E->hovered() != Q.hv)
            {
                log("quest.qdrop act=skip why=hover_changed");
                Q.chkEnd = t;
                return;
            }
            std::string e;
            bool ok = E->inv_call(fn, e);
            Q.via = fn;
            Q.calls += 1;
            if (!ok)
                log(nola::LogLevel::Warn, fmt("quest.qdrop act=call ok=0 fn=%s err=%s", fn, lf_q(e).c_str()));
        }
        else if (Q.chkEnd && t >= *Q.chkEnd)
        {
            Q.st = "win";
            Q.relAt.reset();
            Q.via = "tap_window";
            Q.fb += 1;
            log(fmt("quest.qdrop act=window win_s=%d", static_cast<int>(fl("qdropwin", 4))));
        }
        return;
    }
    if (E->key_d())
        Q.relAt.reset();
    else if (!Q.relAt)
        Q.relAt = t;
    if (Q.relAt && t - *Q.relAt >= fl("qdropwin", 4))
        qdrEnd(Q, "window_expired");
}

void qdrTick()
{
    if (fl("qdrop", 1) != 1)
        return;
    if (!S.qdh)
        S.qdh.emplace();
    Qdh &Q = *S.qdh;
    try
    {
        qdrRun(Q);
    }
    catch (const std::exception &e)
    {
        Q.err += 1;
        if (Q.err <= 5)
            log(nola::LogLevel::Error, "quest.qdrop ok=0 err=" + lf_q(e.what()));
    }
}

Rw &rwInit()
{
    if (!S.rw)
        S.rw.emplace();
    return *S.rw;
}

void questFinishedI(const std::string &quest)
{
    Rw &R = rwInit();
    R.pend.push_back({quest, now()});
}

std::string invDelta(const std::map<std::string, int> &a, const std::map<std::string, int> &b)
{
    QiTab *qt = qiTab();
    std::vector<std::string> r;
    for (auto &[s, n] : b)
    {
        if (qt && qt->S.count(s))
            continue;
        auto it = a.find(s);
        int d = n - (it != a.end() ? it->second : 0);
        if (d > 0)
            r.push_back(s + "x" + std::to_string(d));
    }
    std::sort(r.begin(), r.end());
    return join(r, ",");
}

void rewardTickRun();

// The quest values a DLL reload kept belong to the client session that reload resumes. They are taken once per
// process and dropped unless the reload resumes an active client session, so a later join (to this or another host)
// never starts from a stale cursor.
struct HotResume
{
    bool taken = false;
    std::string evc;
    std::string rwg;
    bool head = false; // the resumed client may jump its first fallback seed to the host's save point
};
HotResume g_hotResume;

HotResume &hotResume()
{
    HotResume &r = g_hotResume;
    if (!r.taken)
    {
        r.taken = true;
        r.evc = x0::hot::logic::take("EVC");
        r.rwg = x0::hot::logic::take("RWG");
        r.head = E && E->hot_client_resume();
        if (!r.head)
        {
            r.evc.clear();
            r.rwg.clear();
        }
    }
    return r;
}

void rewardTick()
{
    if (fl("qreward", 1) != 1)
        return;
    Rw &R = rwInit();
    if (!R.hotIn)
    {
        // The load the applied marks were last synced against: a reload resuming the same session must not drop
        // the marks of rewards applied since that load.
        const std::string g = std::exchange(hotResume().rwg, std::string());
        if (!g.empty() && all_digits(g))
            R.seenGen = std::strtoull(g.c_str(), nullptr, 10);
    }
    hotIn(R, "RW", now());
    rewardTickRun();
}

void rwLedgerLoad(Rw &R)
{
    if (R.ledLoaded)
        return;
    R.ledLoaded = true;
    std::string txt;
    if (!E->read("rw_ledger.txt", txt))
        return;
    for (const auto &ln : lines(txt))
    {
        auto c = split_keep(ln, '\t');
        if (c.size() < 5 || !all_digits(c[0]) || !all_digits(c[1]) || !all_digits(c[3]))
            continue;
        RwLed l;
        l.seq = std::atoll(c[0].c_str());
        l.logN = static_cast<size_t>(std::strtoull(c[1].c_str(), nullptr, 10));
        l.q = c[2];
        l.dm = std::atoll(c[3].c_str());
        l.items = c[4];
        if (l.seq > R.seq)
            R.seq = l.seq;
        R.ledger.push_back(std::move(l));
    }
}

void rwSeenLoad(Rw &R)
{
    if (R.seenLoaded)
        return;
    R.seenLoaded = true;
    std::string txt;
    if (!E->read("rw_seen.txt", txt))
        return;
    for (const auto &ln : lines(txt))
    {
        if (ln.empty())
            continue;
        const size_t tab = ln.find('\t');
        if (tab == std::string::npos)
        {
            // "<kh>:<seq>:<quest>" from before the key carried the campaign id.
            const size_t c = ln.find(':');
            if (c != std::string::npos && c + 1 < ln.size())
                R.seenLegacy.insert(ln.substr(c + 1));
            continue;
        }
        long long at = -1;
        if (all_digits(ln.substr(tab + 1)))
            at = std::atoll(ln.c_str() + tab + 1);
        R.seenDisk[ln.substr(0, tab)] = at;
    }
}

void rwSeenWrite(const Rw &R)
{
    std::string out;
    for (const auto &sq : R.seenLegacy)
        out += "0:" + sq + "\n";
    for (const auto &[key, at] : R.seenDisk)
        out += key + "\t" + (at >= 0 ? std::to_string(at) : std::string("-")) + "\n";
    E->write("rw_seen.txt", out);
}

// A client restore replaces money and items with the record taken at the loaded save's kh, so a reward applied
// after that point is no longer in the client's state and must be able to apply again.
void rwSeenSync(Rw &R)
{
    const uint64_t gen = E->client_loaded_gen();
    if (gen == R.seenGen)
        return;
    const int kh = E->client_loaded_kh();
    if (kh < 0)
        return;
    R.seenGen = gen;
    size_t dropped = 0;
    for (auto it = R.seenDisk.begin(); it != R.seenDisk.end();)
    {
        if (it->second > kh)
        {
            it = R.seenDisk.erase(it);
            ++dropped;
        }
        else
            ++it;
    }
    if (dropped)
        rwSeenWrite(R);
    log(fmt("quest.reward act=seen_sync kh=%d gen=%llu kept=%zu dropped=%zu", kh, static_cast<unsigned long long>(gen),
            R.seenDisk.size(), dropped));
}

// Campaign id and host quest-log size from the host's #B part ("gen,logN,cid,..."); the log size is -1 when absent.
// Empty until the #B part has arrived (a reward checked against a guessed id would miss its applied mark); "c0" for a
// host whose #B carries no campaign id.
std::string rwPeerCid(long long &hostLogN)
{
    const std::string b = part("B");
    hostLogN = -1;
    if (b.empty())
        return {};
    auto p = split_keep(b, ',');
    hostLogN = p.size() >= 2 && all_digits(p[1]) ? std::atoll(p[1].c_str()) : -1;
    return p.size() >= 3 && !p[2].empty() ? p[2] : std::string("c0");
}

void rewardTickRun()
{
    Rw &R = rwInit();
    double t = now();
    Id pw = E->pawn();
    if (!pw)
        return;
    const bool ledOn = fl("qrwledger", 0) == 1;
    if (t >= R.snapAt)
    {
        R.snapAt = t + 3;
        Inv iv = E->inv_snap(pw);
        R.snaps.push_back({t, iv.items, iv.money});
        while (R.snaps.size() > 8)
            R.snaps.erase(R.snaps.begin());
    }
    if (host())
    {
        if (ledOn)
        {
            rwLedgerLoad(R);
            int NV = std::min(4, std::max(1, nv()));
            for (int v = 0; v < NV; ++v)
            {
                int sv = E->peer_sessions_v(v);
                if (sv != R.peerSess[v])
                {
                    R.peerSess[v] = sv;
                    if (sv > 0 && !R.ledger.empty())
                        R.replayUntil = t + 15.0;
                }
            }
        }
        for (size_t i = R.pend.size(); i-- > 0;)
        {
            RwPend p = R.pend[i];
            if (t - p.at >= 3)
            {
                R.pend.erase(R.pend.begin() + static_cast<long>(i));
                const RwSnap *base = nullptr;
                for (auto &s : R.snaps)
                    if (s.t <= p.at - 6)
                        base = &s;
                if (!base && !R.snaps.empty())
                    base = &R.snaps[0];
                if (base)
                {
                    Inv iv = E->inv_snap(pw);
                    std::string items = invDelta(base->items, iv.items);
                    long long dm = static_cast<long long>(std::floor((iv.money - base->money) + 0.5));
                    if (dm < 0)
                        dm = 0;
                    if (dm == 0 && items.empty())
                        log("quest.reward act=skip why=no_gain quest=" + lf_q(p.q));
                    else
                    {
                        R.seq += 1;
                        std::string e = fmt("%lld;%s;%lld;%s", R.seq, p.q.c_str(), dm, items.c_str());
                        R.out.push_back({e, t + fl("resend", 6)});
                        if (ledOn)
                        {
                            qlogLoad();
                            RwLed l{R.seq, S.qs.log.size(), p.q, dm, items};
                            R.ledger.push_back(l);
                            E->append("rw_ledger.txt", fmt("%lld\t%zu\t%s\t%lld\t%s\n", l.seq, l.logN, l.q.c_str(),
                                                           l.dm, l.items.c_str()));
                        }
                        log(fmt("quest.reward act=tx quest=%s base_s=%.0f money=%lld items=%s", p.q.c_str(),
                                p.at - base->t, dm, items.empty() ? "-" : lf_q(items).c_str()));
                    }
                }
            }
        }
    }
    if (!host() || fl("rwtest", 0) == 1)
    {
        if (ledOn && !host())
        {
            rwSeenLoad(R);
            rwSeenSync(R);
        }
        long long hostLogN = -1;
        std::string cid = ledOn ? rwPeerCid(hostLogN) : std::string();
        // A restore in flight overwrites money and items with the record, so a reward applied before it ends
        // would be lost; the host keeps offering it and the rows stay unseen until the restore is done.
        const bool restoring = ledOn && !host() && (E->lshold_busy() || E->vault_restore_busy());
        // Right after a join or a DLL reload the reward offer can arrive before #B: wait a little for the campaign
        // id so the applied marks match, then treat a host that sends no #B as one without a campaign id.
        bool noCid = false;
        bool cidFallback = false;
        if (ledOn && !host() && cid.empty() && !part("W").empty())
        {
            if (R.noCidSince < 0)
                R.noCidSince = t;
            noCid = t - R.noCidSince < 10.0;
            if (!noCid)
            {
                cid = "c0";
                cidFallback = true;
            }
        }
        else
            R.noCidSince = -1;
        if (!cid.empty() && !cidFallback && !R.c0Fallback.empty())
        {
            // The host's campaign id arrived after rewards were applied under the c0 fallback: move those marks to the
            // real id so a later rejoin offering them under it skips them. A host whose id is c0 needs no move.
            size_t moved = 0;
            if (cid != "c0")
                for (const auto &k : R.c0Fallback)
                {
                    auto it = R.seenDisk.find(k);
                    if (it == R.seenDisk.end())
                        continue;
                    const long long at = it->second;
                    R.seenDisk.erase(it);
                    R.seenDisk[cid + k.substr(2)] = at;
                    ++moved;
                }
            R.c0Fallback.clear();
            if (moved)
            {
                rwSeenWrite(R);
                log(fmt("quest.reward act=rekey cid=%s marks=%zu", cid.c_str(), moved));
            }
        }
        for (auto &ent : gm(part("W"), '|'))
        {
            if (restoring || noCid)
                break;
            if (R.seen.count(ent))
                continue;
            R.seen[ent] = t;
            auto p = split_keep(ent, ';');
            if (p.size() < 4)
                continue;
            std::string items = ent.substr(p[0].size() + p[1].size() + p[2].size() + 3);
            if (!all_digits(p[0]) || p[1].empty() || !all_digits(p[2]))
                continue;
            const std::string &q = p[1];
            std::string dkey = cid + ":" + p[0] + ":" + q;
            if (ledOn && !host() && R.seenDisk.count(dkey))
            {
                log(fmt("quest.reward act=skip why=already_applied quest=%s seq=%s", lf_q(q).c_str(), p[0].c_str()));
                continue;
            }
            if (ledOn && !host() && R.seenLegacy.erase(p[0] + ":" + q) > 0)
            {
                // Applied under an older key format: carry it over so the legacy set drains.
                R.seenDisk[dkey] = -1;
                rwSeenWrite(R);
                log(fmt("quest.reward act=skip why=already_applied quest=%s seq=%s legacy=1", lf_q(q).c_str(),
                        p[0].c_str()));
                continue;
            }
            if (E->n7_rw(q))
                continue;
            if (ledOn && !host())
            {
                R.seenDisk[dkey] = hostLogN;
                if (cidFallback)
                    R.c0Fallback.insert(dkey);
                E->append("rw_seen.txt",
                          dkey + "\t" + (hostLogN >= 0 ? std::to_string(hostLogN) : std::string("-")) + "\n");
            }
            double m0 = E->money(pw);
            long long dm = std::atoll(p[2].c_str());
            if (dm > 0)
                E->add_money(pw, dm);
            double m1 = E->money(pw);
            bool hasItemAdd = false;
            double earliestAdd = t;
            if (!host() && S.qc)
            {
                const std::string qPre = q.empty() ? std::string() : (q + "_");
                for (const auto &kv : S.qc->s2c)
                {
                    if (t - kv.second <= 15.0 && kv.first.find("_ItemAdd_") != std::string::npos &&
                        (qPre.empty() || starts(kv.first, qPre)))
                    {
                        hasItemAdd = true;
                        if (kv.second < earliestAdd)
                            earliestAdd = kv.second;
                    }
                }
            }
            const RwSnap *base = nullptr;
            Inv curInv;
            if (hasItemAdd && !R.snaps.empty())
            {
                double cut = std::min(t - 9.0, earliestAdd - 1e-6);
                for (const auto &s : R.snaps)
                    if (s.t <= cut)
                        base = &s;
                if (base)
                    curInv = E->inv_snap(pw);
            }
            std::vector<std::string> got;
            size_t i = 0;
            auto w = [](char c) { return lalnum(c) || c == '_' || c == '-'; };
            while (i < items.size())
            {
                if (!w(items[i]))
                {
                    ++i;
                    continue;
                }
                size_t j = i;
                while (j < items.size() && w(items[j]))
                    ++j;
                size_t k = j;
                while (k > i + 1 && !(items[k - 1] == 'x' && k < j && ldigit(items[k])))
                    --k;
                if (k <= i + 1)
                {
                    i = j;
                    continue;
                }
                size_t xk = k - 1, d = k;
                while (d < items.size() && ldigit(items[d]))
                    ++d;
                std::string sid = items.substr(i, xk - i), nn = items.substr(k, d - k), e;
                int want_n = std::atoi(nn.c_str());
                int already_got = 0;
                if (hasItemAdd && base)
                {
                    auto ci = curInv.items.find(sid);
                    auto bi = base->items.find(sid);
                    int cn = ci != curInv.items.end() ? ci->second : 0;
                    int bn = bi != base->items.end() ? bi->second : 0;
                    int credited = 0;
                    auto cr = R.rxCredit.find(sid);
                    if (cr != R.rxCredit.end())
                    {
                        for (const auto &c : cr->second)
                            if (c.at > base->t)
                                credited += c.n;
                    }
                    already_got = std::max(0, cn - bn - credited);
                }
                int need = want_n - already_got;
                if (already_got > 0 && need <= 0)
                {
                    if (want_n > 0)
                        R.rxCredit[sid].push_back({earliestAdd, want_n});
                    got.push_back(sid + "+0:dup");
                }
                else
                {
                    int grant = already_got > 0 ? need : want_n;
                    if (already_got > 0)
                        R.rxCredit[sid].push_back({earliestAdd, already_got});
                    bool ok = E->give(sid, grant, e);
                    if (ok && grant > 0)
                        R.rxCredit[sid].push_back({t, grant});
                    got.push_back(sid + "+" + std::to_string(grant) + (ok ? "" : ":err"));
                }
                i = d;
            }
            log(fmt("quest.reward act=rx quest=%s money_from=%.0f money_to=%.0f items=%s", q.c_str(), m0, m1,
                    got.empty() ? "-" : lf_q(join(got, ",")).c_str()));
        }
        for (auto it = R.seen.begin(); it != R.seen.end();)
            it = t - it->second > 30 ? R.seen.erase(it) : std::next(it);
        for (auto it = R.rxCredit.begin(); it != R.rxCredit.end();)
        {
            auto &v = it->second;
            v.erase(std::remove_if(v.begin(), v.end(), [&](const RwCredit &c) { return t - c.at > 30.0; }), v.end());
            it = v.empty() ? R.rxCredit.erase(it) : std::next(it);
        }
    }
}

std::string rewardOut()
{
    if (!S.rw || fl("qreward", 1) != 1 || !host())
        return "";
    double t = now();
    std::vector<std::string> r;
    std::set<std::string> dup;
    for (auto &o : S.rw->out)
        if (t < o.untilT && dup.insert(o.e).second)
            r.push_back(o.e);
    if (fl("qrwledger", 0) == 1 && t < S.rw->replayUntil && !S.rw->ledger.empty())
    {
        size_t start = S.rw->ledger.size() > 16 ? S.rw->ledger.size() - 16 : 0;
        for (size_t i = start; i < S.rw->ledger.size(); ++i)
        {
            const auto &l = S.rw->ledger[i];
            std::string e = fmt("%lld;%s;%lld;%s", l.seq, l.q.c_str(), l.dm, l.items.c_str());
            if (dup.insert(e).second)
                r.push_back(std::move(e));
        }
    }
    return r.empty() ? std::string() : "#W:" + join(r, "|");
}

template <class Fn> void guarded(const char *name, int *counter, const char *, Fn &&fn)
{
    try
    {
        fn();
    }
    catch (const std::exception &e)
    {
        if (!counter)
            return;
        *counter += 1;
        if (*counter <= 5)
            log(nola::LogLevel::Error, fmt("quest.err fn=%s err=%s", name, lf_q(e.what()).c_str()));
    }
    catch (...)
    {
        if (!counter)
            return;
        *counter += 1;
        if (*counter <= 5)
            log(nola::LogLevel::Error, fmt("quest.err fn=%s err=unknown", name));
    }
}
} // namespace detail

using namespace detail;

Hooks &hooks()
{
    return g_hooks;
}
bool busy_of(const BusyIn &in, std::string &why)
{
    bool view = false;
    for (const auto &v : in.views)
        if (s2m_dlgview::shown(v.first, v.second))
            view = true;
    if (in.lead_dlg || in.host_dlg || view)
    {
        why = "dialog";
        return true;
    }
    if (in.cine || in.pc_cine)
    {
        why = "cinematic";
        return true;
    }
    return false;
}
void bind(Env *env)
{
    E = env;
}
Env *env()
{
    return E;
}

void reset()
{
    S = State();
    g_qitLoaded = 0;
    g_qit = QiTab();
    g_gear = s2m_quest_kit::Gear();
    g_gearLoaded = false;
    g_qlogBase.reset();
    g_qdropKey.reset();
    g_evLoaded = 0;
    g_ev.clear();
    g_cuApply = false;
    g_qskipAt = -1e9;
    g_qskipErr = false;
    g_hotResume = HotResume();
    if (E)
        E->reset_qg();
}

void role_changed()
{
    if (E)
    {
        E->trig_hold_set({});
        E->reset_qg();
    }
    bool trigLoaded = S.trig && S.trig->rowsLoaded;
    std::vector<TrigRow> trigRowsSaved;
    if (trigLoaded)
        trigRowsSaved = std::move(S.trig->rows);

    int qdrLoaded = S.qdrLoaded;
    QdrTab qdrtSaved = std::move(S.qdrt);
    auto qskipSaved = std::move(S.qskip);

    int qcLoaded = S.qc ? S.qc->loaded : 0;
    std::map<std::string, QcRow> qcTab;
    std::map<uint32_t, std::string> qcByH;
    if (qcLoaded > 0)
    {
        qcTab = std::move(S.qc->tab);
        qcByH = std::move(S.qc->byH);
    }

    int qbLoaded = S.qb ? S.qb->loaded : 0;
    std::map<std::string, QbNode> qbTab;
    std::map<uint32_t, std::string> qbByH;
    std::map<std::string, std::string> qbAns, qbLcN, qbLcA;
    std::map<uint32_t, std::string> qbAnsH;
    if (qbLoaded > 0)
    {
        qbTab = std::move(S.qb->tab);
        qbByH = std::move(S.qb->byH);
        qbAns = std::move(S.qb->ans);
        qbAnsH = std::move(S.qb->ansH);
        qbLcN = std::move(S.qb->lcN);
        qbLcA = std::move(S.qb->lcA);
    }

    S = State();
    g_qlogBase.reset();
    g_qdropKey.reset();
    g_cuApply = false;

    if (trigLoaded)
    {
        S.trig.emplace();
        S.trig->rowsLoaded = true;
        S.trig->rows = std::move(trigRowsSaved);
    }
    S.qdrLoaded = qdrLoaded;
    S.qdrt = std::move(qdrtSaved);
    S.qskip = std::move(qskipSaved);
    if (qcLoaded != 0)
    {
        S.qc.emplace();
        S.qc->loaded = qcLoaded;
        S.qc->tab = std::move(qcTab);
        S.qc->byH = std::move(qcByH);
    }
    if (qbLoaded != 0)
    {
        S.qb.emplace();
        S.qb->loaded = qbLoaded;
        S.qb->tab = std::move(qbTab);
        S.qb->byH = std::move(qbByH);
        S.qb->ans = std::move(qbAns);
        S.qb->ansH = std::move(qbAnsH);
        S.qb->lcN = std::move(qbLcN);
        S.qb->lcA = std::move(qbLcA);
    }
    if (E)
    {
        if (!host())
        {
            // The #EV cursor and its identity base seed in evCliSeed() once the loaded save's kh is known.
            SQ().evBase = UINT64_MAX;
        }
        log(std::string("quest.role to=") + (host() ? "host" : "client") + " reset=1");
    }
}

void tick100()
{
    // The S2C skip table must exist before any quest event is applied — the #S/#Q replay drains inside
    // tick100_rb(), i.e. before the trigger table settles (quest.trig_ready) and long before the first join replay.
    qskipWarm();
    tick100_rb();
    tick100_trig();
    tick100_qp();
    tick100_qi();
    tick100_qb();
}

bool evDiagHasApply()
{
    const EvDiag &D = S.evDiag;
    return D.applied != 0 || D.skipped != 0 || D.covered != 0 || D.failed != 0;
}

void evDiagFlushApply()
{
    if (!evDiagHasApply())
        return;
    EvDiag &D = S.evDiag;
    const double t = now();
    const uint64_t winS = D.applyT0 > -1e8 ? static_cast<uint64_t>(std::max(0.0, t - D.applyT0)) : 0;
    log(s2m_evstream::format_cli_apply(D.applyEp, D.applied, D.skipped, D.covered, D.failed, D.firstSeq, D.lastSeq,
                                       winS));
    D.applied = 0;
    D.skipped = 0;
    D.covered = 0;
    D.failed = 0;
    D.firstSeq = 0;
    D.lastSeq = 0;
    D.applyT0 = -1e9;
}

// Resumes the #EV cursor a DLL reload kept, so a live client neither re-seeds nor replays history it already applied.
void evCliHotIn()
{
    if (S.evHotIn || host())
        return;
    S.evHotIn = true;
    const std::string v = std::exchange(hotResume().evc, std::string());
    if (v.empty())
        return;
    hotResume().head = false; // the kept cursor is exact: no head jump
    auto p = split_keep(v, ',');
    if (p.size() != 6)
        return;
    for (const auto &x : p)
        if (!all_digits(x))
            return;
    auto u = [&](size_t i) { return static_cast<uint64_t>(std::strtoull(p[i].c_str(), nullptr, 10)); };
    S.evCli.epoch = u(0);
    S.evCli.nextSeq = std::max<uint64_t>(1, u(1));
    S.evCli.seededKh = static_cast<int64_t>(u(2));
    S.evCli.seededGen = u(3);
    SQ().evBase = u(4);
    S.evCli.saveKh = u(5);
    S.evCli.buf.clear();
    log(fmt("quest.hot_in name=EVC epoch=%llu next=%llu seeded_kh=%lld gen=%llu base=%llu",
            static_cast<unsigned long long>(S.evCli.epoch), static_cast<unsigned long long>(S.evCli.nextSeq),
            static_cast<long long>(S.evCli.seededKh), static_cast<unsigned long long>(S.evCli.seededGen),
            static_cast<unsigned long long>(SQ().evBase)));
}

// Seeds the client #EV cursor from the loaded save's kh. role_changed() runs before the vault records that kh, so this
// is polled every tick until the cursor is seeded. Until then nothing is acked, so the host keeps this joiner's seed
// pending instead of replaying its log from the top.
bool evCliSeed()
{
    evCliHotIn();
    const int loadedKh = E->client_loaded_kh();
    const uint64_t loadedGen = E->client_loaded_gen();
    const bool hasPawn = E->pawn() != 0;
    const bool lsholdBusy = E->lshold_busy();
    const bool rbReady = rbReadyI();
    const bool vaultBusy = E->vault_restore_busy();
    const int64_t want = s2m_save::ev_cli_seed_kh(loadedKh, S.evCli.seededKh, hasPawn, lsholdBusy, rbReady, vaultBusy);
    if (want < 0)
    {
        const char *why =
            s2m_save::ev_cli_wait_why(loadedKh, S.evCli.seededKh, hasPawn, lsholdBusy, rbReady, vaultBusy);
        if (why[0] != '\0')
        {
            EvDiag &D = S.evDiag;
            const double t = now();
            if (std::strcmp(why, D.waitWhy) != 0)
            {
                D.waitWhy = why;
                D.waitSince = t;
                D.waitLogAt = t;
                log(fmt("quest.ev_wait why=%s held_s=0", why));
            }
            else if (t - D.waitLogAt >= 30.0)
            {
                D.waitLogAt = t;
                const uint64_t heldS = static_cast<uint64_t>(std::max(0.0, t - D.waitSince));
                log(fmt("quest.ev_wait why=%s held_s=%llu", why, static_cast<unsigned long long>(heldS)));
            }
        }
        return false;
    }
    if (S.evDiag.waitWhy[0] != '\0')
    {
        S.evDiag.waitWhy = "";
        S.evDiag.waitSince = -1e9;
        S.evDiag.waitLogAt = -1e9;
    }
    const bool reseed = want != S.evCli.seededKh || (loadedKh >= 0 && loadedGen != S.evCli.seededGen);
    if (reseed)
    {
        evDiagFlushApply();
        const int64_t prevSeeded = S.evCli.seededKh;
        const char *act = loadedKh < 0 ? "fallback0" : (prevSeeded < 0 ? "seed" : "reseed");
        S.evCli.seed(static_cast<uint64_t>(want), loadedKh >= 0 ? loadedGen : S.evCli.seededGen);
        SQ().evBase = static_cast<uint64_t>(want);
        // A reloaded DLL that kept no cursor is still standing in a live world: it already holds the host's history,
        // so it resumes at the host's save point (like a join) instead of replaying the whole log from zero.
        S.evHotHead = std::exchange(hotResume().head, false) && loadedKh < 0 && prevSeeded < 0;
        S.evDiag.needAckLog = true;
        const std::string line =
            s2m_evstream::format_cli_seed(act, static_cast<uint64_t>(want), prevSeeded, loadedKh, hasPawn, lsholdBusy,
                                          rbReady, vaultBusy, SQ().evBase, S.evCli.epoch);
        if (loadedKh < 0)
            log(nola::LogLevel::Warn, line);
        else
            log(line);
    }
    return true;
}

void evStreamTick()
{
    if (fl("qevstream", 0) != 1 || fl("qsync", 0) != 1)
        return;
    if (host())
    {
        qlogLoad();
        const uint64_t ep = static_cast<uint64_t>(std::max<long long>(1, rbGen() + 1));
        if (!S.evSynced || S.evHost.log.size() != S.qs.log.size() || S.evHost.epoch != ep)
        {
            const bool wasSynced = S.evSynced;
            const s2m_evstream::Host::Snap before = S.evHost.snapshot();
            std::vector<std::string> items;
            items.reserve(S.qs.log.size());
            for (const auto &x : S.qs.log)
                items.push_back(x.e);
            const uint64_t newSaveKh = save_kh_of(S.qs.log);
            const bool epChanged = ep != before.epoch;
            const bool shrank = items.size() < before.logSize;
            const bool saveKhChanged = newSaveKh != before.saveKh;
            S.evHost.set_save_kh(newSaveKh);
            S.evHost.sync_from_log(items, ep);
            S.evSynced = true;
            if (!wasSynced || epChanged || shrank || saveKhChanged)
            {
                const s2m_evstream::Host::Snap after = S.evHost.snapshot();
                const bool rebuilt = epChanged || shrank || (!wasSynced && before.logSize == 0 && after.logSize > 0);
                log(s2m_evstream::format_host_event("sync", -1, before, after, rebuilt));
            }
        }
        int NV = std::min(4, std::max(1, nv()));
        for (int v = 0; v < NV; ++v)
        {
            std::string ea;
            if (has_partv(v, "EA", ea))
            {
                const s2m_evstream::Host::Snap before = S.evHost.snapshot();
                const bool wasPending = S.evHost.seedPending[v];
                uint64_t cliEp = 0, cliAck = 0;
                const bool parsed = s2m_evstream::Host::parse_ack(ea, cliEp, cliAck);
                S.evHost.on_ack(v, ea);
                const s2m_evstream::Host::Snap after = S.evHost.snapshot();
                if ((wasPending && !S.evHost.seedPending[v]) ||
                    (!wasPending && parsed && cliEp == 0 && after.ackV[v] != before.ackV[v]))
                {
                    log(s2m_evstream::format_host_event("ack_seed", v, before, after, false) + " ea=" + lf_q(ea));
                }
                else if (!wasPending && parsed && cliEp != 0 && cliEp != before.epoch)
                {
                    if (!S.evDiag.foreignValid[v] || S.evDiag.foreignCliEp[v] != cliEp ||
                        S.evDiag.foreignHostEp[v] != before.epoch)
                    {
                        S.evDiag.foreignValid[v] = true;
                        S.evDiag.foreignCliEp[v] = cliEp;
                        S.evDiag.foreignHostEp[v] = before.epoch;
                        log(s2m_evstream::format_host_event("ack_foreign", v, before, after, false));
                    }
                }
            }
        }
        return;
    }
    if (!rbReadyI())
        return;
    if (!evCliSeed())
        return;
    if (evDiagHasApply() && now() - S.evDiag.applyT0 >= 60.0)
        evDiagFlushApply();
    // An autosave flush is pending (csWait) or queued (csQueue): hold #EV so quest events never apply mid-save.
    auto &Q = SQ();
    if (s2m_save::ev_held(Q))
        return;
    std::string evp;
    if (!E->part("EV", evp) || evp.empty())
        return;
    uint64_t skh = 0;
    const s2m_evstream::Client::Snap cliBefore = S.evCli.snapshot();
    S.evCli.ingest(evp, skh);
    if (S.evHotHead && S.evCli.epoch != 0)
    {
        S.evHotHead = false;
        if (S.evCli.nextSeq <= skh)
        {
            S.evCli.nextSeq = skh + 1;
            S.evCli.buf.erase(S.evCli.buf.begin(), S.evCli.buf.upper_bound(skh));
            S.evCli.seededKh = static_cast<int64_t>(skh);
            Q.evBase = skh;
            log(fmt("quest.ev_seed act=hot_head kh=%llu epoch=%llu", static_cast<unsigned long long>(skh),
                    static_cast<unsigned long long>(S.evCli.epoch)));
        }
    }
    if (cliBefore.epoch != 0 && S.evCli.epoch != cliBefore.epoch)
        Q.evBase = std::min(Q.evBase, skh);
    if (S.evCli.epoch != cliBefore.epoch)
    {
        evDiagFlushApply();
        log(s2m_evstream::format_cli_epoch(cliBefore, S.evCli.snapshot(), skh, Q.evBase));
    }
    E->applied(); // syncs Q.ap to the current pawn before the identity dedupe reads it
    const uint64_t ep = S.evCli.epoch;
    S.evCli.drain(
        [&](uint64_t seq, const std::string &ev, bool live) -> bool {
            EvDiag &D = S.evDiag;
            auto noteSeq = [&]() {
                if (!evDiagHasApply())
                {
                    D.applyEp = ep;
                    D.firstSeq = seq;
                    D.applyT0 = now();
                }
                D.lastSeq = seq;
            };
            if (s2m_save::ev_covered(Q, ev, ep, seq))
            {
                noteSeq();
                ++D.covered;
                return true;
            }
            Applied r = questApplyEv(ev, live);
            if (r.ok && (r.r == 1 || r.r == -1))
            {
                s2m_save::ev_mark(Q, ev, ep, seq);
                noteSeq();
                if (r.r == 1)
                    ++D.applied;
                else
                    ++D.skipped;
                return true;
            }
            noteSeq();
            ++D.failed;
            return false;
        },
        8);
}

std::string evOutV(int v)
{
    if (!host() || fl("qevstream", 0) != 1 || fl("qsync", 0) != 1)
        return "";
    if (v < 0 || v >= 4)
        return "";
    return S.evHost.emit(v);
}

std::string eaOut()
{
    if (host() || fl("qevstream", 0) != 1 || fl("qsync", 0) != 1)
        return "";
    // Nothing is acked before the cursor is seeded: an unseeded #EA:0,0 would replay the log from the top.
    if (!evCliSeed())
        return "";
    const uint64_t curEp = S.evCli.epoch;
    if (S.evDiag.needAckLog || S.evDiag.lastAckEp != curEp)
    {
        const bool first = S.evDiag.needAckLog;
        S.evDiag.needAckLog = false;
        S.evDiag.lastAckEp = curEp;
        log(s2m_evstream::format_cli_ack(S.evCli.snapshot(), first));
    }
    return S.evCli.ack();
}

// A joiner's view attached: hold #EV to that view until its loaded-save cursor arrives (see Host::on_join).
void on_view_join(int v)
{
    if (host())
    {
        const s2m_evstream::Host::Snap before = S.evHost.snapshot();
        S.evHost.on_join(v);
        if (v >= 0 && v < 4)
            log(s2m_evstream::format_host_event("join", v, before, S.evHost.snapshot(), false));
    }
}

void tick100_rb()
{
    if (!E)
        return;
    guarded("rbTick", &S.b6err, "", [] { rbTick(); });
    guarded("evStreamTick", nullptr, "", [] { evStreamTick(); });
    guarded("rewardTick", &S.c22err, "", [] { rewardTick(); });
    guarded("safeZoneTick", nullptr, "", [] { safeZoneTick(); });
}

void tick100_trig()
{
    if (!E)
        return;
    guarded("trigTick", nullptr, "", [] { trigTick(); });
    guarded("haTick", nullptr, "", [] { haTick(); });
}

void tick100_qp()
{
    if (!E)
        return;
    guarded("qpTick", nullptr, "", [] { qpTick(); });
}

void tick100_qb()
{
    if (!E)
        return;
    guarded("qbTick", nullptr, "", [] { qbTick(); });
}

int qb_fire(const std::string &node, const std::string &pin, bool fin, std::string &sub)
{
    if (!E)
        return 0;
    int r = 0;
    guarded("qbFire", nullptr, "", [&] { r = qbFire(node, pin, fin, sub); });
    return r;
}

bool qb_answer(const std::string &phrase)
{
    if (!E)
        return true;
    bool r = true;
    guarded("qbAnswer", nullptr, "", [&] { r = qbAnswer(phrase); });
    return r;
}

void qb_on_show(const std::string &phrase)
{
    if (!E)
        return;
    guarded("qbOnShow", nullptr, "", [&] { qbOnShow(phrase); });
}

bool qb_on()
{
    return E && qbOn();
}

void tick100_qi()
{
    if (!E)
        return;
    guarded("qiTick", nullptr, "", [] { qiTick(); });
    guarded("qdrTick", nullptr, "", [] { qdrTick(); });
}

void tick1000()
{
    if (!E)
        return;
    S.beat += 1;
    if (S.beat % 5 == 0)
        guarded("questRollback", nullptr, "", [] { questRollback(); });
    guarded("qlogFlush", nullptr, "", [] { qlogFlush(); });
    guarded("qdTick", nullptr, "", [] { qdTick(); });
    guarded("qcTick", nullptr, "", [] { qcTick(); });
}

void console(std::string_view full)
{
    if (!E)
        return;
    guarded("questCmd", nullptr, "", [&] { questCmd(full); });
}

void key_d_pressed()
{
    if (!E)
        return;
    S.qdrKeyAt = now();
}

std::string out_qn()
{
    return E ? trigOut() : std::string();
}
std::string out_qnc()
{
    return E ? condPresOut() : std::string();
}
std::string out_w()
{
    return E ? rewardOut() : std::string();
}
std::string out_j()
{
    return E ? questOutJ() : std::string();
}
std::string out_qd()
{
    return E ? qdOut() : std::string();
}
std::string out_qh()
{
    return E ? haOut() : std::string();
}
std::string out_s()
{
    return E ? catchupOut() : std::string();
}
std::string out_qd_v(int v)
{
    return E ? qdOutV(v) : std::string();
}
std::string out_s_v(int v)
{
    return E ? catchupOutV(v) : std::string();
}
std::string out_b()
{
    return E ? rbOut() : std::string();
}
std::string out_qi()
{
    return E ? qiOut() : std::string();
}
std::string out_qf()
{
    return E ? qcOut() : std::string();
}
std::string out_qb()
{
    return E ? qbOut() : std::string();
}
std::string out_ev()
{
    return E ? evOutV(0) : std::string();
}
std::string out_ev_v(int v)
{
    return E ? evOutV(v) : std::string();
}
std::string out_ea()
{
    return E ? eaOut() : std::string();
}

bool qi_table_on()
{
    return E && qiTab() != nullptr;
}
bool is_quest_item(std::string_view sid)
{
    if (!E)
        return false;
    QiTab *T = qiTab();
    return T && T->S_idx.count(sid) > 0;
}
int qi_need(std::string_view sid)
{
    if (!E)
        return 0;
    QiTab *T = qiTab();
    if (!T)
        return 0;
    auto it = T->S_idx.find(sid);
    return it == T->S_idx.end() ? 0 : it->second;
}
const std::vector<std::string> &qi_list()
{
    static const std::vector<std::string> none;
    if (!E)
        return none;
    QiTab *T = qiTab();
    return T ? T->list : none;
}
const std::map<std::string, int> &qi_needs()
{
    static const std::map<std::string, int> none;
    if (!E)
        return none;
    QiTab *T = qiTab();
    return T ? T->S : none;
}

bool qi_corpse(Id o, const std::string &id)
{
    if (!E || fl("qitem", 0) != 1)
        return false;
    QiTab *T = qiTab();
    if (!T)
        return false;
    std::vector<std::pair<std::string, int>> got;
    for (auto &s : T->list)
    {
        int n = qiCount(o, s);
        if (n > 0)
            got.push_back({s, n});
    }
    if (got.empty())
        return false;
    for (auto &g : got)
        log(fmt("quest.qitem act=corpse id=%s sid=%s n=%d %s", lf_q(id).c_str(), g.first.c_str(), g.second,
                qiGive(g.first, g.second, "client_loot", false).c_str()));
    log("quest.qitem act=corpse_keep id=" + lf_q(id));
    return true;
}

bool qi_host_keep(const std::string &id, Id pw)
{
    if (!E || fl("qitem", 0) != 1 || !host() || id.empty())
        return false;
    QiTab *T = qiTab();
    if (!T)
        return false;
    Qi &Q = S.qi;
    auto k = Q.keep.find(id);
    if (k != Q.keep.end())
        return k->second;
    std::optional<std::string> keep;
    for (size_t at = id.find('@'); at != std::string::npos && !keep; at = id.find('@', at + 1))
    {
        auto p = split_keep(std::string_view(id).substr(at + 1), ',');
        if (p.size() != 3)
            continue;
        bool good = true;
        for (auto &s : p)
        {
            if (s.empty())
                good = false;
            for (char c : s)
                if (!ldigit(c) && c != '-' && c != '.')
                    good = false;
        }
        if (!good)
            continue;
        double a, b, c;
        if (!tonum(p[0], a) || !tonum(p[1], b) || !tonum(p[2], c))
            break;
        double x = a * 10, y = b * 10, z = c * 10, r = fl("qir", 400), r2 = r * r;
        for (auto &ps : T->pos)
            if ((ps.x - x) * (ps.x - x) + (ps.y - y) * (ps.y - y) + (ps.z - z) * (ps.z - z) <= r2)
            {
                keep = ps.guid + " " + ps.sids;
                break;
            }
        break;
    }
    if (!keep && starts(id, "BP_AI_Human_C"))
    {
        Id o = pw ? E->interacted(pw) : 0;
        if (o)
            for (auto &s : T->list)
                if (qiCount(o, s) > 0)
                {
                    keep = "corpse:" + s;
                    break;
                }
    }
    Q.keep[id] = keep.has_value();
    if (keep)
        log("quest.qitem act=host_keep id=" + lf_q(id) + " match=" + lf_q(*keep));
    return Q.keep[id];
}

void qi_reset()
{
    Qi &Q = S.qi;
    Q.based = false;
    Q.bn = 0;
    Q.sent.clear();
    Q.pend.clear();
    Q.hold.clear();
    Q.re.clear();
}

Applied quest_apply(const std::string &kind, const std::optional<std::string> &a, const std::optional<std::string> &b,
                    const std::optional<std::string> &c, const std::optional<std::string> &sid, bool live)
{
    if (!E)
        return Applied{false, -1, std::nullopt, "no_env"};
    try
    {
        return questApplyI(kind, a, b, c, sid, live);
    }
    catch (const std::exception &x)
    {
        return Applied{false, -1, std::nullopt, x.what()};
    }
}
Applied quest_apply_ev(const std::string &ev, bool live)
{
    if (!E)
        return Applied{false, -1, std::nullopt, "no_env"};
    g_cuApply = true;
    Applied r;
    try
    {
        r = questApplyEv(ev, live);
    }
    catch (...)
    {
        g_cuApply = false;
        throw;
    }
    g_cuApply = false;
    return r;
}
void rb_done(const std::string &why)
{
    if (E)
        rbDoneI(why);
}
bool rb_ready()
{
    return E ? rbReadyI() : true;
}
void rb_bump(const std::string &why)
{
    if (E)
        rbBumpI(why);
}
void camp_rotate(const std::string &why)
{
    if (E)
        campRotateI(why);
}
std::string camp_id()
{
    if (!E || !host())
        return std::string();
    return campId();
}
std::size_t host_log_size()
{
    if (!E)
        return 0;
    qlogLoad();
    return S.qs.log.size();
}
std::optional<int64_t> host_gen()
{
    if (!S.qs.gen)
        return std::nullopt;
    return static_cast<int64_t>(*S.qs.gen);
}
void quest_finished(const std::string &quest)
{
    if (E)
        questFinishedI(quest);
}
bool qp_skip(const std::string &sid)
{
    return E ? qpSkipI(sid) : false;
}

std::string status()
{
    std::string s = fmt("quest: seq=%lld got=%d sent=%d log=%d qi.seq=%lld qi.out=%d", S.qs.seq, S.qs.got, S.qs.sent,
                        static_cast<int>(S.qs.log.size()), S.qi.seq, static_cast<int>(S.qi.out.size()));
    if (S.trig)
        s += fmt(" trig.qn=%lld out=%d", S.trig->qn, static_cast<int>(S.trig->out.size()));
    if (S.qd)
        s += fmt(" qdiv rn=%lld rep=%d roll=%d", S.qd->rn, S.qd->nrep, S.qd->nroll);
    if (S.qp)
        s += fmt(" qpick skip=%d", S.qp->skip);
    if (S.qc)
        s += fmt(" qcatch ok=%d miss=%d defer=%d own=%d%s%s", S.qc->nok, S.qc->nmiss, S.qc->ndefer,
                 static_cast<int>(S.qc->own.size()),
                 S.qc->nadd || S.qc->nitem ? fmt(" add=%d item=%d", S.qc->nadd, S.qc->nitem).c_str() : "",
                 S.qc->cur ? (" cur=" + S.qc->cur->sid).c_str() : "");
    if (S.qb && S.qb->loaded > 0)
        s += fmt(
            " qbranch nos=%d respostas=%d rec=%d ok=%d sub=%d hold=%d force=%d rel=%d ref=%d mir=%d err=%d defer=%d "
            "dup=%d held=%d",
            static_cast<int>(S.qb->tab.size()), static_cast<int>(S.qb->ans.size()), S.qb->nrec, S.qb->nok, S.qb->nsub,
            S.qb->nhold, S.qb->nforce, S.qb->nrel, S.qb->nref, S.qb->nmir, S.qb->nerr, S.qb->ndefer, S.qb->ndup,
            static_cast<int>(S.qb->held.size()));
#ifndef S2M_QUEST_STANDALONE
    if (S.qs.cuEmit || S.qs.cuSkip)
        s += fmt(" s_tx=%d/%d", S.qs.cuEmit, S.qs.cuEmit + S.qs.cuSkip);
    if (S.qb && S.qb->loaded > 0 &&
        (S.qb->txEmit || S.qb->txSkip || S.qb->ffTotal || S.qb->ncoal || S.qb->ntxPulse || S.qb->nrxLatch))
        s += fmt(" qb_tx=%d/%d ff=%d coal=%d tx_pulse=%d rx_latch=%d", S.qb->txEmit, S.qb->txEmit + S.qb->txSkip,
                 S.qb->ffTotal, S.qb->ncoal, S.qb->ntxPulse, S.qb->nrxLatch);
#endif
    return s;
}

SceneBridge &scene_bridge()
{
    return g_sb;
}
void set_io_urgent(void (*fn)(const char *))
{
    g_io_urgent = fn;
}
void set_allow_radio(void (*fn)(const char *))
{
    g_allow_radio = fn;
}
void qbOnRx(std::string_view val)
{
    if (!E || host() || fl("qbranch", 1) != 1 || val.empty())
        return;
    Qb &B = qbSt();
    B.rxBuf.assign(val.data(), val.size());
    B.hasRx = true;
    B.nrxLatch += 1;
}
void hotFlush()
{
    if (!E)
        return;
    if (S.qi.hotIn)
    {
        hotOut(S.qi, "QI");
        qixOut(S.qi);
    }
    if (S.rw && S.rw->hotIn)
    {
        hotOut(*S.rw, "RW");
        if (!host() && S.rw->seenGen)
            (void)x0::hot::logic::keep("RWG", std::to_string(S.rw->seenGen));
    }
    if (!host() && S.evCli.seededKh >= 0)
        (void)x0::hot::logic::keep(
            "EVC", fmt("%llu,%llu,%lld,%llu,%llu,%llu", static_cast<unsigned long long>(S.evCli.epoch),
                       static_cast<unsigned long long>(S.evCli.nextSeq), static_cast<long long>(S.evCli.seededKh),
                       static_cast<unsigned long long>(S.evCli.seededGen), static_cast<unsigned long long>(SQ().evBase),
                       static_cast<unsigned long long>(S.evCli.saveKh)));
}
uint64_t digest_applied()
{
    if (!E)
        return 0;
    if (host())
    {
        // The host applies into its quest log: hash the (event, count) multiset the client holds.
        qlogLoad();
        return s2m_save::applied_digest_log(S.qs.log, [](const LogE &x) -> std::string_view { return x.e; });
    }
    return s2m_save::applied_digest(E->applied());
}
bool is_hub_autodoor_node_sid(std::string_view sid)
{
    return isHubAutoDoorNodeSid(sid);
}

// Host only: 0 when the quest log has no journal entry for `quest` (not started, or not a journal quest),
// 2 when it holds a quest-level Finish/Fail/Cancel, 1 otherwise (started and still running).
int quest_journal_state(const std::string &quest)
{
    if (!E || !host())
        return 0;
    qlogLoad();
    const std::string pre = "J," + quest + ",";
    int st = 0;
    for (const LogE &l : S.qs.log)
    {
        if (l.e.rfind(pre, 0) != 0)
            continue;
        st = 1;
        auto f = gm(l.e, ',');
        if (f.size() >= 4 && f[2] == "-" && (f[3] == "Finish" || f[3] == "Fail" || f[3] == "Cancel"))
            return 2;
    }
    return st;
}
} // namespace s2m_quest

extern "C" void s2m_quest_hot_flush()
{
    s2m_quest::hotFlush();
}

extern "C" int s2m_quest_journal_state(const char *quest)
{
    return quest ? s2m_quest::quest_journal_state(quest) : 0;
}

extern "C" double s2m_quest_host_last_event_at()
{
    return s2m_quest::detail::g_lastEvAt;
}
