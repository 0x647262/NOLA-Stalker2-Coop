#include "s2x_int.h"
#include "s2n_nat_api.h"
#include "s2x_istate_nat.h"
#include "s2m_bodies.h"
#include "s2m_damage.h"
#include "s2m_quest.h"
#include "s2r_x0.h"
#include "s2n_join_api.h"
#include "s2x_extern.h"
#include <algorithm>
#include <cstdlib>
#include <map>
#include <utility>
#include <vector>

extern "C" bool s2n_nat_is_own(uint64_t a) { return s2nat::own(a); }
extern "C" bool s2n_nat_is_listed_addr(uint64_t a) { return s2nat::listed_addr(a); }
extern "C" bool s2n_nat_is_listed_uid(int32_t uid) { return s2nat::listed(uid); }
extern "C" bool s2n_nat_park_twin(uint64_t a, long long uid) { return s2nat::park_twin(a, (int32_t)uid); }
extern "C" bool s2n_nat_inert(uint64_t a, long long uid, int on) { return s2nat::inert(a, (int32_t)uid, on); }
extern "C" void s2n_nat_host_view_reset(int view);
namespace s2nat { bool poll_fresh(); }

namespace x0::in
{
    namespace
    {
        int g_err = 0;
        double g_brAt = -1;
        int g_lre = -1;
        int g_ci = -1, g_cs = -1;
        bool g_hostWasOn = false;
        bool g_hostMcWasOn = false;

        uint64_t addr(const Ref& r) { return r.valid() ? r.address() : 0; }
        uint64_t local_pawn() { return addr(first_of(L"BP_Stalker2Character_C")); }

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

        void err(const char* where)
        {
            if (++g_err <= 5) logf(LogLevel::Error, "npc.nat_err act=%s err=exception", where);
        }

        bool mc_mode() { return hub() && views() > 1 && fi("natmc", 1) == 1; }

        Ref body_of(bool tgt, int v)
        {
            auto& b = bodies_v();
            auto& f = tgt ? b.target : b.puppet;
            if (f) return f(v);
            if (v != 0) return Ref{};
            return tgt ? m01::target() : m01::puppet();
        }

        std::string host_view_out(int v)
        {
            if (!mc_mode() || fi("natnpc", 0) != 1 || !is_host())
            {
                if (v == 0 && g_hostMcWasOn)
                {
                    g_hostMcWasOn = false;
                    try { s2nat::host_views(local_pawn(), {}); }
                    catch (...) { err("host_mc_off"); }
                }
                return std::string();
            }
            if (v == 0)
            {
                g_hostMcWasOn = true;
                std::vector<s2nat::Player> pl;
                each_view([&](int w, const Snap& s, const Peer& p) {
                    if (!s.ok || !s.has_pos || p.state != Peer::up) return;
                    s2nat::Player q;
                    q.view = w; q.pid = view_pid(w); q.x = s.x; q.y = s.y; q.z = s.z;
                    q.pup = addr(body_of(false, w)); q.tgt = addr(body_of(true, w));
                    pl.push_back(q);
                });
                try { s2nat::host_views(local_pawn(), pl); }
                catch (...) { err("host_mc"); return std::string(); }
            }
            return s2nat::host_view(v);
        }

        void client_bodies()
        {
            std::vector<s2nat::Body> o;
            if (views() > 1)
                for (int v = 1; v < views(); ++v)
                {
                    uint64_t a = addr(body_of(false, v));
                    if (a) o.push_back({view_pid(v), a});
                }
            s2nat::bodies(my_pid(), o);
        }

        std::string host_out()
        {
            if (fi("natnpc", 0) != 1 || !is_host() || mc_mode())
            {
                if (g_hostWasOn)
                {
                    g_hostWasOn = false;
                    try { s2nat::host(0, 0, 0, 0, 0, 0, 0); }
                    catch (...) { err("host_off"); }
                }
                return std::string();
            }
            const Snap& r = remote();
            const Peer& p = peer();
            if (!r.ok || !r.has_pos || p.state != Peer::up)
            {
                if (g_hostWasOn)
                {
                    g_hostWasOn = false;
                    try { s2nat::host(0, 0, 0, 0, 0, 0, 0); }
                    catch (...) { err("host_disc"); }
                }
                return std::string();
            }
            g_hostWasOn = true;
            try { return s2nat::host(1, local_pawn(), r.x, r.y, r.z, addr(m01::puppet()), addr(m01::target())); }
            catch (...) { err("host"); return std::string(); }
        }

        void client(int via)
        {
            bool on = fi("natnpc", 0) == 1;
            std::string nn, nl;
            if (on && !s2nat::poll_fresh()) { rpart("NN", nn); rpart("NL", nl); }
            client_bodies();
            auto& lp = m01::ext().loot_pending;
            bool busy = m01::adopt_pending() || m01::world_held() || (lp && lp());
            try { s2nat::client(on ? 1 : 0, nn, nl, on ? local_pawn() : 0, addr(m01::puppet()), addr(m01::target()), busy ? 1 : 0, via); }
            catch (...) { err("client"); }
            if (via == 1) g_brAt = now();
        }

        bool br_on() { return fi("natbroff", 0) != 1 && s2nat::natbr() == 1; }

        bool g_flagsDirty = true;

        void tick100()
        {
            if (g_flagsDirty)
            {
                g_flagsDirty = false;
                s2nat::Config cfg;
                cfg.natcb = fi("b168off", 0) == 1 ? 0 : 1;
                cfg.natlookst = (int)fi("natlookst", 0);
                cfg.natpark = (int)fi("natpark", 0);
                cfg.nathys = fd("nathys", 1.0);
                cfg.natparkage = fd("natparkage", 10.0);
                cfg.natmut = (int)fi("natmut", 1);
                cfg.natadopt_kept = (int)fi("natadopt_kept", 1);
                cfg.offanim = (int)fi("offanim", 1);
                cfg.offvb = (int)fi("offvb", 1);
                cfg.natwpnsid = (int)fi("natwpnsid", 0);
                cfg.natwpnarm = (int)fi("natwpnarm", 1);
                cfg.natcpdmg = std::clamp((int)fi("natcpdmg", 2), 0, 2);
                cfg.natcphp = fi("natcphp", 1) == 1 ? 1 : 0;
                cfg.natcover = fi("natcover", 1) == 1 ? 1 : 0;
                cfg.natmsec = fi("natmsec", 1) == 1 ? 1 : 0;
                cfg.natmre = fi("natmre", 1) == 1 ? 1 : 0;
                cfg.natgenmre = fi("natgenmre", 1) == 1 ? 1 : 0;
                cfg.natmloop = fi("natmloop", 1) == 1 ? 1 : 0;
                cfg.natmsecq = fi("natmsecq", 1) == 1 ? 1 : 0;
                cfg.natmkeep = fi("natmkeep", 1) == 1 ? 1 : 0;
                cfg.natmovl = fi("natmovl", 1) == 1 ? 1 : 0;
                cfg.natrmoff = fi("natrmoff", 1) == 1 ? 1 : 0;
                cfg.natnavw = fi("natnavw", 1) == 1 ? 1 : 0;
                cfg.natwpnhid = fi("natwpnhid", 1) == 1 ? 1 : 0;
                cfg.natlooksec = fi("natlooksec", 1) == 1 ? 1 : 0;
                cfg.natmutlook = fi("natmutlook", 1) == 1 ? 1 : 0;
                cfg.natgenmk = fi("natgenmk", 1) == 1 ? 1 : 0;
                cfg.natmidsc = fi("natmidsc", 1) == 1 ? 1 : 0;
                cfg.natdmg = fi("natdmg", 0) == 1 ? 1 : 0;
                cfg.natmc = fi("natmc", 1) == 1 ? 1 : 0;
                cfg.natgait = (int)std::clamp<int64_t>(fi("natgait", 1), 0, 2);
                cfg.natmab = (int)std::clamp<int64_t>(fi("natmab", 3), 0, 3);
                cfg.natcloak = fi("natcloak", 1) == 1 ? 1 : 0;
                cfg.natcopy = fi("natcopy", 1) == 1 ? 1 : 0;
                cfg.natlegs = fi("natlegs", 1) == 1 ? 1 : 0;
                cfg.natmbh = fi("natmbh", 1) == 1 ? 1 : 0;
                cfg.natqgsafe = fi("natqgsafe", 1) == 1 ? 1 : 0;
                cfg.natlostfix = fi("natlostfix", 1) == 1 ? 1 : 0;
                cfg.nateqfix = fi("nateqfix", 1) == 1 ? 1 : 0;
                cfg.natkinmv = fi("natkinmv", 1) == 1 ? 1 : 0;
                cfg.nateqsync = fi("nateqsync", 1) == 1 ? 1 : 0;
                cfg.natturn = fi("natturn", 1) == 1 ? 1 : 0;
                cfg.natkin = fi("natkin", 1) == 1 ? 1 : 0;
                cfg.natkinord = fi("natkinord", 1) == 1 ? 1 : 0;
                cfg.natkinstop = fi("natkinstop", 0) == 1 ? 1 : 0;
                cfg.natkinreq = fi("natkinreq", 1) == 1 ? 1 : 0;
                cfg.natkinpin = fi("natkinpin", 1) == 1 ? 1 : 0;
                cfg.natgaitcp = fi("natgaitcp", 1) == 1 ? 1 : 0;
                cfg.natloco = fi("natloco", 1) == 1 ? 1 : 0;
                cfg.natlocoprm = fi("natlocoprm", 1) == 1 ? 1 : 0;
                cfg.natlocofl = fi("natlocofl", 1) == 1 ? 1 : 0;
                cfg.nattraj = fi("nattraj", 1) == 1 ? 1 : 0;
                cfg.nattrajv = fi("nattrajv", 1) == 1 ? 1 : 0;
                cfg.natlocosf = fi("natlocosf", 1) == 1 ? 1 : 0;
                cfg.nattrajown = fi("nattrajown", 0) == 1 ? 1 : 0;
                cfg.natcpvel = fi("natcpvel", 1) == 1 ? 1 : 0;
                cfg.natprops = fi("natprops", 1) == 1 ? 1 : 0;
                cfg.natdupfix = fi("natdupfix", 1) == 1 ? 1 : 0;
                cfg.natwpnlocal = fi("natwpnlocal", 1) == 1 ? 1 : 0;
                cfg.npcvis = fi("npcvis", 1) == 1 ? 1 : 0;
                cfg.natqg = fi("natqg", 1) == 1 ? 1 : 0;
                cfg.natfd = fi("natfd", 1) == 1 ? 1 : 0;
                cfg.natdeadall = fi("natdeadall", 1) == 1 ? 1 : 0;
                cfg.nathotkeep = fi("nathotkeep", 1) == 1 ? 1 : 0;
                cfg.natdeadkeep = fi("natdeadkeep", 1) == 1 ? 1 : 0;
                cfg.natdeadpos = fi("natdeadpos", 1) == 1 ? 1 : 0;
                cfg.natwide = fi("natwide", 1) == 1 ? 1 : 0;
                cfg.natfar = fi("natfar", 1) == 1 ? 1 : 0;
                cfg.natfardead = fd("natfardead", 4500.0);
                cfg.natrhost = fi("natrhost", 1) == 1 ? 1 : 0;
                cfg.natcpcap = (int)std::clamp<int64_t>(fi("natcpcap", 256), 64, 512);
                cfg.natdyncls = fi("natdyncls", 1) == 1 ? 1 : 0;
                cfg.natlog = fi("natlog", 0) == 1 ? 1 : 0;
                cfg.natkind = fd("natkind", 60.0);
                cfg.natdmax = fd("natdmax", 500.0);
                cfg.natdcap = fd("natdcap", 1000.0);
                cfg.natwoundfix = fi("natwoundfix", 1) == 1 ? 1 : 0;
                cfg.natdeathfx = fi("natdeathfx", 1) == 1 ? 1 : 0;
                s2nat::apply_config(cfg);

                int lre = (int)fi("natlookre", 0);
                if (lre != g_lre)
                {
                    g_lre = lre;
                    if (lre != 0) logf(LogLevel::Debug, "npc.lookre val=%d copies=%d", lre, s2nat::cfg_lookre());
                }
            }
            bool cli = !is_host() && coop();
            int ci = cli && fi("clinert", 1) == 1 ? 1 : 0, cs = cli && fi("cldmgsrc", 1) == 1 ? 1 : 0;
            s2nat::cfg_inert(ci, cs, ci || cs ? local_pawn() : 0, ci || cs ? addr(m01::puppet()) : 0, ci || cs ? addr(m01::target()) : 0);
            if (ci != g_ci || cs != g_cs)
            {
                g_ci = ci; g_cs = cs;
                logf(LogLevel::Debug, "npc.clinert clinert=%d cldmgsrc=%d", ci, cs);
            }
            if ((!is_host() || fi("natnpc", 0) != 1) && (g_hostWasOn || g_hostMcWasOn))
            {
                if (g_hostWasOn) { g_hostWasOn = false; try { s2nat::host(0, 0, 0, 0, 0, 0, 0); } catch (...) { err("host_off"); } }
                if (g_hostMcWasOn) { g_hostMcWasOn = false; try { s2nat::host_views(local_pawn(), {}); } catch (...) { err("host_mc_off"); } }
            }
            if (is_host()) return;
            if (!(br_on() && g_brAt >= 0 && now() - g_brAt < 0.35)) client(0);
        }

        bool guid_listed(const std::string& hex)
        {
            if (hex.size() != 32) return false;
            Ref cm = find_path(L"/Script/Stalker2.Default__CppMediator");
            if (!cm) return false;
            int32_t g[4];
            for (int i = 0; i < 4; ++i) g[i] = (int32_t)(uint32_t)std::strtoul(hex.substr(i * 8, 8).c_str(), nullptr, 16);
            Call c(cm, L"GetActorByGuid");
            c.raw(L"TargetGUID", g, sizeof(g));
            if (!c.run()) return false;
            Ref a = c.ro();
            return a.valid() && s2nat::listed_addr(a.address());
        }

        void load_classes()
        {
            std::vector<TsvRow> rows;
            std::string e;
            if (!data_tsv("nat_classes.tsv", rows, &e)) { logf(LogLevel::Warn, "npc.classes ok=0 file=nat_classes.tsv err=%s", lf_q(e).c_str()); return; }
            std::map<std::string, s2nat::ClsRow> by;
            for (const TsvRow& r : rows)
            {
                if (r.key.size() < 2) continue;
                s2nat::ClsRow& c = by[r.key[0]];
                c.cls = r.key[0];
                if (r.key[1] == "kind") c.kind = r.v;
                else if (r.key[1] == "sid") c.sid = r.v;
                else if (r.key[1] == "hpmax") c.hpmax = std::atof(r.v.c_str());
                else if (r.key[1] == "walk") c.walk = std::atof(r.v.c_str());
                else if (r.key[1] == "run") c.run = std::atof(r.v.c_str());
                else if (r.key[1] == "sprint") c.sprint = std::atof(r.v.c_str());
                else if (r.key[1] == "invis") c.invis = std::atof(r.v.c_str());
            }
            std::vector<s2nat::ClsRow> v;
            int mut = 0;
            int spd = 0, inv = 0;
            for (auto& [k, c] : by) { v.push_back(c); mut += c.kind != "human"; spd += c.kind != "human" && c.walk > 0 && c.run > 0; inv += c.invis > 0; }
            s2nat::classes(v);
            logf("npc.classes ok=1 count=%d mutants=%d with_speed=%d with_invis=%d", (int)v.size(), mut, spd, inv);
        }

        void init()
        {
            s2n_nat_install();
            load_classes();
            own_tag(Mod::x0, "NN", [] { return host_out(); });
            own_tag_view(Mod::x0, "NNV", [](int v) { return host_view_out(v); });
            on_view_session(Mod::x0, [](int v, const Peer&) { if (is_host()) s2n_nat_host_view_reset(v); });
            every(Mod::x0, "natCl", Rate::t50, [] { tick100(); }, ord::t100_natCl);
            every(Mod::x0, "natFeed", Rate::frame, [] { nat_feed_tick(); });
            auto& h = s2m_quest::hooks();
            h.qi_npcadd = [](std::string_view sid) { return s2nat::qi_npcadd(std::string(sid)); };
            h.qr_npc = [](std::string_view sid) -> std::optional<std::string> {
                std::string g;
                if (!s2nat::qr_npc(std::string(sid), g)) return std::nullopt;
                return g;
            };
            h.nat_guid_listed = [](const std::string& guid) { return guid_listed(guid); };
            m01::add_own_check(Mod::x0, [](const Ref& r) { return r.valid() && s2nat::own(r.address()); });
            s2m::damage::links().nd_on = [] { return s2nat::nd_on() == 1; };
            s2m::damage::links().last_cause = [](double& age) { return s2nat::last_cause(age); };
            auto& dl = s2m::damage::links();
            dl.ff_bodies = [](bool on, const std::vector<s2m::damage::FfBody>& b) {
                std::vector<s2nat::FfBody> o;
                for (const auto& x : b)
                    if (x.body.valid()) o.push_back({x.view, x.pid, x.body.address(), x.puppet ? 1 : 0});
                s2nat::ff_bodies(on ? 1 : 0, o);
            };
            dl.ff_take = [] {
                std::vector<s2m::damage::FfHit> o;
                for (const s2nat::FfHit& h : s2nat::ff_take())
                {
                    s2m::damage::FfHit x;
                    x.view = h.view;
                    x.pid = h.pid;
                    x.puppet = h.puppet != 0;
                    for (int k = 0; k < 5; ++k) x.f[k] = h.f[k];
                    x.ty = h.ty;
                    x.src = h.src;
                    x.b7a = h.b7a;
                    x.b7b = h.b7b;
                    x.bn = h.bn;
                    for (int k = 0; k < 6; ++k) x.v[k] = h.v[k];
                    x.bone = h.bone;
                    o.push_back(std::move(x));
                }
                return o;
            };
            dl.ff_apply = [](const Ref& pw, const s2m::damage::FfHit& h) {
                if (!pw.valid()) return 0;
                s2nat::FfHit x;
                for (int k = 0; k < 5; ++k) x.f[k] = (float)h.f[k];
                x.ty = (uint8_t)h.ty;
                x.src = (uint8_t)h.src;
                x.b7a = (uint8_t)h.b7a;
                x.b7b = (uint8_t)h.b7b;
                x.bn = (uint32_t)h.bn;
                for (int k = 0; k < 6; ++k) x.v[k] = h.v[k];
                x.bone = h.bone;
                return s2nat::ff_apply(pw.address(), x);
            };
            dl.ff_stat = [](bool& any) {
                return s2nat::ff_status(any);
            };
            dl.md_cfg = [](bool on) { s2nat::md_cfg(on ? 1 : 0); };
            dl.md_take = [] {
                std::vector<s2m::damage::MdHit> o;
                for (const s2nat::MdHit& h : s2nat::md_take())
                {
                    s2m::damage::MdHit x;
                    x.uid = h.uid;
                    for (int k = 0; k < 5; ++k) x.f[k] = h.f[k];
                    x.ty = h.ty;
                    x.src = h.src;
                    x.b7a = h.b7a;
                    x.b7b = h.b7b;
                    x.bn = h.bn;
                    for (int k = 0; k < 6; ++k) x.v[k] = h.v[k];
                    x.bone = h.bone;
                    o.push_back(std::move(x));
                }
                return o;
            };
            dl.md_find = [](int64_t uid) -> Ref {
                if (uid <= 0 || uid > 0x7FFFFFFF) return Ref{};
                uint64_t a = s2nat::md_find((int32_t)uid);
                return a ? Ref::addr(a) : Ref{};
            };
            dl.md_replicated = [](int view, int64_t uid) {
                if (uid <= 0 || uid > 0x7FFFFFFF) return false;
                return s2nat::replicated_to(view, (int32_t)uid);
            };
            dl.md_apply = [](const Ref& npc, const s2m::damage::MdHit& h, int64_t atk) {
                if (!npc.valid()) return 0;
                s2nat::MdHit x;
                x.uid = (int32_t)h.uid;
                for (int k = 0; k < 5; ++k) x.f[k] = (float)h.f[k];
                x.ty = (uint8_t)h.ty;
                x.src = (uint8_t)h.src;
                x.b7a = (uint8_t)h.b7a;
                x.b7b = (uint8_t)h.b7b;
                x.bn = (uint32_t)h.bn;
                for (int k = 0; k < 6; ++k) x.v[k] = h.v[k];
                x.bone = h.bone;
                return s2nat::md_apply(npc.address(), x, atk);
            };
            dl.md_stat = [](bool& any) { return s2nat::md_status(any); };
            dl.held_weapon = [](const Ref& pawn, s2m::damage::HeldWpn& out) {
                out = {};
                if (!pawn.valid()) return false;
                static uint64_t cPawn = 0;
                static double cAt = -1e9;
                static bool cOk = false;
                static s2m::damage::HeldWpn cVal{};
                const uint64_t pa = pawn.address();
                const double now = x0::now();
                if (pa == cPawn && now - cAt < 0.20)
                {
                    if (!cOk) return false;
                    out = cVal;
                    return true;
                }
                cPawn = pa;
                cAt = now;
                char hb[128] = {};
                if (!s2n_hand_sid(hb, (int)sizeof hb) || hb[0] == 0)
                {
                    cOk = false;
                    return false;
                }
                std::string handSid(hb);
                s2x_isn::HeldWpn hw;
                if (s2x_isn::held_weapon(pa, handSid, hw))
                {
                    out.sid = std::move(hw.sid);
                    out.ammoSid = std::move(hw.ammoSid);
                    out.ammoType = hw.ammoType;
                    out.cal = hw.cal;
                    out.rounds = hw.rounds;
                    out.mode = hw.mode;
                    out.dur = hw.dur;
                    out.hasAmmo = hw.hasAmmo;
                    cVal = out;
                    cOk = true;
                    return true;
                }
                out.sid = std::move(handSid);
                out.hasAmmo = false;
                cVal = out;
                cOk = true;
                return true;
            };
            on_flag(Mod::x0, "", [](const std::string&, const Val&, const Val&) { g_flagsDirty = true; });
            status(Mod::x0, [] { return s2nat::b164_status(); });
            nat_frame_fn() = [](const char*& top_name, double& top_ms) -> double {
                return s2nat::last_tick_ms(top_name, top_ms);
            };
            nat_perf_fn() = [](bool reset_win) -> NatPerfInfo {
                s2nat::Perf sp = s2nat::perf_snapshot(reset_win);
                NatPerfInfo o;
                o.ok = true;
                o.last_ms = sp.last_ms;
                o.last_top = sp.last_top;
                o.last_top_ms = sp.last_top_ms;
                o.pe_fail = sp.pe_fail;
                o.no_fn = sp.no_fn;
                o.host_npcs = sp.host_npcs;
                o.copies_live = sp.copies_live;
                o.copies_dead = sp.copies_dead;
                o.copies_parked = sp.copies_parked;
                o.cp_cap_hits = sp.cp_cap_hits;
                o.steps.reserve(sp.steps.size());
                for (auto& st : sp.steps)
                    o.steps.push_back({st.name, st.dn, st.n, st.dms, st.dmx, st.ms, st.mx, st.dover, st.over, st.exc});
                return o;
            };
        }
        ::x0::ModReg g_reg(Mod::x0, "nat", &init);
    }

    void nat_after_read()
    {
        if (is_host() || !br_on()) return;
        client(1);
    }

    void nat_feed_tick()
    {
        if (!port(Mod::x0)) return;
        bool mb = s2r::x0_mailbox();
        s2nat::feed_mode(mb);
        if (!mb) return;
        auto& B = bridge();
        std::string t;
        if (!s2r::x0_in(t)) return;
        B.mb_last = t;
        size_t z = t.find('\x1a');
        if (z != std::string::npos) t.resize(z);
        s2nat::feed(std::move(t), x0::now());
    }
}

namespace x0
{
    BodiesV& bodies_v()
    {
        static BodiesV b;
        return b;
    }
}

extern "C" bool s2x_nd_send_ok() { return !x0::port(x0::Mod::damage) || s2m::damage::nd_send_allowed(); }
extern "C" bool s2x_nd_apply_ok() { return !x0::port(x0::Mod::damage) || s2m::damage::nd_apply_allowed(); }
extern "C" void s2x_nd_sent(double amount) { if (x0::port(x0::Mod::damage)) s2m::damage::nd_sent(amount); }
extern "C" void s2x_nd_applied(double amount, double hp0, double hp1) { if (x0::port(x0::Mod::damage)) s2m::damage::nd_applied(amount, hp0, hp1); }
