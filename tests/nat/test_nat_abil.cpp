// NPC ability relay and generic summon templates: pure decision logic against the
// generated data/nat_abilities.tsv.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>
#include "../../src/s2n_ability_logic.h"
#include "../../src/s2n_nat_api.h"

static int g_fail = 0, g_ok = 0;
#define CHECK(c, ...)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (c)                                                                                                         \
            ++g_ok;                                                                                                    \
        else                                                                                                           \
        {                                                                                                              \
            ++g_fail;                                                                                                  \
            std::printf("FAIL %s:%d ", __FILE__, __LINE__);                                                            \
            std::printf(__VA_ARGS__);                                                                                  \
            std::printf("\n");                                                                                         \
        }                                                                                                              \
    } while (0)

using s2n_abil::Why;

static const char *kFaust =
    "/Game/_STALKER2/Animations/Characters/Faust/Montages/MG_Faust_PSY_Strike.MG_Faust_PSY_Strike";
static const char *kFaustWound =
    "/Game/_STALKER2/Animations/Characters/Faust/Montages/MG_Faust_PSY_Strike_wound.MG_Faust_PSY_Strike_wound";
static const char *kSnorkGrowl =
    "/Game/_STALKER2/Animations/Creatures/snork/AnimSequences/Montages/MG_snork_combat_growl.MG_snork_combat_growl";
static const char *kControllerRoar =
    "/Game/_STALKER2/Animations/Creatures/controller/AnimSequences/combat/other/MG_controller_roar.MG_controller_roar";
static const char *kController =
    "/Game/_STALKER2/Animations/Creatures/controller/Montages/MG_ControllerPsyStrike.MG_ControllerPsyStrike";
static const char *kBloodsuckerClaw = "/Game/_STALKER2/Animations/Creatures/bloodsucker/bloodsucker_scaled/Montages/"
                                      "MG_bloodsucker_attack_left.MG_bloodsucker_attack_left";

static std::vector<std::string> cells(const std::string &ln)
{
    std::vector<std::string> v;
    std::stringstream ss(ln);
    std::string c;
    while (std::getline(ss, c, '\t'))
        v.push_back(c);
    return v;
}

// The real table, as the DLL reads it: k1 k2 k3 t v, key cells without their type letter.
static bool load(s2n_abil::Table &t, const char *path, int &rows)
{
    std::ifstream f(path);
    std::string ln;
    if (!f || !std::getline(f, ln) || ln != "k1\tk2\tk3\tt\tv")
        return false;
    while (std::getline(f, ln))
    {
        if (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        std::vector<std::string> c = cells(ln);
        if (c.size() != 5 || c[0].size() < 2 || c[1].size() < 2 || c[2].size() < 2)
            return false;
        t.add(c[0].substr(1), c[1].substr(1), c[2].substr(1), c[4]);
        ++rows;
    }
    return true;
}

static std::string pk(const char *p)
{
    return s2nmab::pack_path(p);
}

static void t_table(const s2n_abil::Table &t, int rows)
{
    CHECK(rows > 0 && t.montages() > 0, "table rows=%d montages=%zu", rows, t.montages());
    // Summon templates come from the data: Faust's clone is in, real species are out.
    const auto &tp = t.templates();
    for (const char *want : {"FaustSummon", "PseudoDogCombatSummon", "PseudoDogRetreatSummon", "Bayun_Collar_Clone"})
        CHECK(tp.count(want) == 1, "summon template %s missing", want);
    for (const char *no : {"Blinddog", "Boar", "Tushkan"})
        CHECK(tp.count(no) == 0, "species %s must not be a summon template", no);
    // No effect is ever the "empty" sentinel or blank, has no type, or a chance outside (0, 1].
    int fx = 0;
    for (const char *m : {kFaust, kFaustWound, kController, kBloodsuckerClaw, kSnorkGrowl})
    {
        const auto *c = t.find(pk(m));
        CHECK(c && !c->empty(), "montage %s present", m);
        if (!c)
            continue;
        for (const auto &a : *c)
            for (const s2n_abil::Fx &e : a.fx)
            {
                ++fx;
                CHECK(!e.sid.empty() && e.sid != "empty", "sentinel effect %s on %s", e.sid.c_str(), a.sid.c_str());
                CHECK(!e.type.empty(), "effect %s has no type", e.sid.c_str());
                CHECK(e.chance > 0 && e.chance <= 1, "effect %s chance %g", e.sid.c_str(), e.chance);
            }
    }
    CHECK(fx > 8, "effects seen %d", fx);
}

static void t_templates(const s2n_abil::Table &t)
{
    const std::unordered_set<std::string> saved = s2nat::g_summonTemplates;
    // Without the table the three clones the first release knew are used.
    s2nat::g_summonTemplates.clear();
    CHECK(s2nat::summon_proto_sid("PseudoDogCombatSummon") && s2nat::summon_proto_sid("Bayun_Collar_Clone"),
          "fallback keeps the known clones");
    CHECK(!s2nat::summon_proto_sid("FaustSummon"), "Faust's clone is only known through the table");
    s2nat::set_summon_templates(t.templates());
    CHECK(s2nat::summon_proto_sid("FaustSummon"), "FaustSummon is a clone template");
    CHECK(!s2nat::summon_proto_sid("Boar") && !s2nat::summon_proto_sid("Blinddog") &&
              !s2nat::summon_proto_sid("Tushkan") && !s2nat::summon_proto_sid("Faust"),
          "species and the real Faust are not clones");
    // The first-sight marker looks at the prototype only: a human-class row (Faust's clones share
    // Faust's class) is marked exactly like a mutant row.
    s2nat::g_phantomOn = true;
    CHECK(std::string(s2nat::phantom_first_why(false, "FaustSummon") ? s2nat::phantom_first_why(false, "FaustSummon")
                                                                     : "") == "proto",
          "human-class clone row marked by prototype");
    CHECK(std::string(s2nat::phantom_first_why(true, "") ? s2nat::phantom_first_why(true, "") : "") == "class",
          "phantom class is marked");
    CHECK(s2nat::phantom_first_why(false, "Faust") == nullptr && s2nat::phantom_first_why(false, "Boar") == nullptr &&
              s2nat::phantom_first_why(false, "") == nullptr,
          "ordinary rows are not marked");
    // The client reads the host bit on any row, human or mutant.
    CHECK(s2nat::phantom_row(s2nat::kHostPhantom, std::string()) && s2nat::phantom_row(0, "FaustSummon") &&
              !s2nat::phantom_row(1u << 20, "Faust"),
          "client phantom_row");
    s2nat::g_phantomOn = false;
    CHECK(s2nat::phantom_first_why(false, "FaustSummon") == nullptr && s2nat::phantom_first_why(true, "") == nullptr &&
              !s2nat::phantom_row(s2nat::kHostPhantom, "FaustSummon"),
          "natphantom=0 marks nothing");
    s2nat::g_phantomOn = true;
    s2nat::g_summonTemplates = saved;
}

static void t_classes()
{
    std::ifstream f("../../data/nat_classes.tsv");
    std::string ln;
    std::string kind;
    while (std::getline(f, ln))
    {
        std::vector<std::string> c = cells(ln);
        if (c.size() == 4 && c[0] == "sBP_AI_PsyPhantomHuman_C" && c[1] == "skind")
            kind = c[3];
    }
    CHECK(kind == "human_phantom", "psy phantom human kind is %s", kind.c_str());
}

static bool has(const std::vector<s2n_abil::Fx> &v, const char *s)
{
    return std::any_of(v.begin(), v.end(), [&](const s2n_abil::Fx &f) { return f.sid == s; });
}

static void t_lookup(const s2n_abil::Table &t)
{
    // A montage shared by three abilities: only what all of them apply is relayed.
    const auto *c = t.find(pk(kFaust));
    CHECK(c && c->size() == 3, "faust psy strike candidates %zu", c ? c->size() : 0);
    s2n_abil::Resolved r = s2n_abil::resolve(t, pk(kFaust));
    CHECK(r.why == Why::ok && r.cand == 3 && r.los, "faust resolve why=%s cand=%zu", s2n_abil::why_name(r.why), r.cand);
    CHECK(r.fx.size() == 2 && has(r.fx, "PSYPointsFaustEffect") && has(r.fx, "ControllerConcussionComposite"),
          "faust common effects (%zu)", r.fx.size());
    CHECK(!has(r.fx, "PSYDamageFaustEffect") && !has(r.fx, "KnockDown"), "faust damage and knock-down are not common");
    CHECK(std::fabs(r.dmaxCm - 10000.0) < 1e-6, "faust range %g", r.dmaxCm);
    CHECK(std::fabs(r.gapS - 18.0) < 1e-6, "faust gap follows the ability cooldown: %g", r.gapS);
    // One candidate: its own effects.
    r = s2n_abil::resolve(t, pk(kFaustWound));
    CHECK(r.why == Why::ok && r.cand == 1 && r.fx.size() == 1 && r.fx[0].sid == "FadePostProcess_Quest",
          "wound strike why=%s", s2n_abil::why_name(r.why));
    // Two controller abilities share one effect, and it is a damage effect: off by default.
    r = s2n_abil::resolve(t, pk(kController));
    CHECK(r.why == Why::damage_only && r.cand == 2 && r.fx.empty() && r.dmgSkipped == 1,
          "controller strike default why=%s skipped=%zu", s2n_abil::why_name(r.why), r.dmgSkipped);
    r = s2n_abil::resolve(t, pk(kController), s2n_abil::kFxPlain | s2n_abil::kFxDamage);
    CHECK(r.why == Why::ok && r.fx.size() == 1 && r.fx[0].sid == "RoarDamageControllerEffect" && r.dmgSkipped == 0,
          "controller strike with damage effects");
    // A melee attack applies its effects on a hit, which the damage relay carries.
    r = s2n_abil::resolve(t, pk(kBloodsuckerClaw));
    CHECK(r.why == Why::type, "claw attack why=%s", s2n_abil::why_name(r.why));
    CHECK(s2n_abil::resolve(t, pk("/Game/Nope/Nothing.Nothing")).why == Why::no_montage, "unknown montage");
    // The game never applies an effect listed with Chance 0 (the snork growl's StrongBleeding).
    r = s2n_abil::resolve(t, pk(kSnorkGrowl), 3);
    CHECK(r.why == Why::no_fx && !has(r.fx, "StrongBleeding"), "snork growl why=%s", s2n_abil::why_name(r.why));
    // A roar that cannot see through occluders needs a line of sight and is capped by its visibility distance.
    r = s2n_abil::resolve(t, pk(kControllerRoar), 3);
    CHECK(r.why == Why::ok && r.los && std::fabs(r.dmaxCm - 1000) < 1e-6, "controller roar los=%d range=%g", r.los,
          r.dmaxCm);
    // The wire form of the path is what both sides look up.
    CHECK(pk(kFaust).find_first_of(",;") == std::string::npos && pk(kFaust).size() < std::string(kFaust).size(),
          "packed path %s", pk(kFaust).c_str());
}

static void t_synthetic()
{
    s2n_abil::Table t;
    // Shared montage with nothing in common.
    t.add("/Game/A/M1.M1", "RoarA", "type", "Roar");
    t.add("/Game/A/M1.M1", "RoarA", "fx", "FxA,FxB");
    t.add("/Game/A/M1.M1", "RoarB", "type", "Roar");
    t.add("/Game/A/M1.M1", "RoarB", "fx", "FxC");
    s2n_abil::Resolved r = s2n_abil::resolve(t, pk("/Game/A/M1.M1"));
    CHECK(r.why == Why::ambig && r.cand == 2, "disjoint effects skip as ambig (%s)", s2n_abil::why_name(r.why));
    // One candidate without effects.
    t.add("/Game/A/M2.M2", "RoarC", "type", "Roar");
    CHECK(s2n_abil::resolve(t, pk("/Game/A/M2.M2")).why == Why::no_fx, "no effects");
    // A summon next to a roar on the same montage is not relayable.
    t.add("/Game/A/M3.M3", "RoarD", "type", "Roar");
    t.add("/Game/A/M3.M3", "RoarD", "fx", "FxA");
    t.add("/Game/A/M3.M3", "SumD", "type", "Summon");
    CHECK(s2n_abil::resolve(t, pk("/Game/A/M3.M3")).why == Why::type, "mixed types");
    // Range: the smallest candidate range, the default when none gives one.
    t.add("/Game/A/M4.M4", "R1", "type", "Roar");
    t.add("/Game/A/M4.M4", "R1", "fx", "Fx");
    t.add("/Game/A/M4.M4", "R1", "dmax", "3000");
    t.add("/Game/A/M4.M4", "R2", "type", "Roar");
    t.add("/Game/A/M4.M4", "R2", "fx", "Fx");
    t.add("/Game/A/M4.M4", "R2", "dmax", "2000");
    t.add("/Game/A/M4.M4", "R3", "type", "Roar");
    t.add("/Game/A/M4.M4", "R3", "fx", "Fx");
    r = s2n_abil::resolve(t, pk("/Game/A/M4.M4"));
    CHECK(r.why == Why::ok && std::fabs(r.dmaxCm - 2000) < 1e-6, "smallest range %g", r.dmaxCm);
    t.add("/Game/A/M5.M5", "R4", "type", "Roar");
    t.add("/Game/A/M5.M5", "R4", "fx", "Fx");
    r = s2n_abil::resolve(t, pk("/Game/A/M5.M5"));
    CHECK(std::fabs(r.dmaxCm - s2n_abil::kDefaultRangeCm) < 1e-6 && s2n_abil::kDefaultRangeCm == 6000.0,
          "default range %g", r.dmaxCm);
    CHECK(std::fabs(r.gapS - s2n_abil::kRateGapS) < 1e-6, "no cooldown gives the 1 s gap (%g)", r.gapS);
    // Types, chances and the shared-effect chance (the smallest) in either row order.
    t.add("/Game/A/M6.M6", "R5", "type", "Roar");
    t.add("/Game/A/M6.M6", "R5", "fc", "1,0.25");
    t.add("/Game/A/M6.M6", "R5", "ft", "Composite,Damage");
    t.add("/Game/A/M6.M6", "R5", "fx", "FxP,FxD");
    t.add("/Game/A/M6.M6", "R6", "type", "Roar");
    t.add("/Game/A/M6.M6", "R6", "fx", "FxD,FxP");
    t.add("/Game/A/M6.M6", "R6", "ft", "Damage,Composite");
    t.add("/Game/A/M6.M6", "R6", "fc", "0.5,1");
    t.add("/Game/A/M6.M6", "R6", "cd", "12");
    r = s2n_abil::resolve(t, pk("/Game/A/M6.M6"), 3);
    CHECK(r.why == Why::ok && r.fx.size() == 2, "typed effects (%zu)", r.fx.size());
    for (const s2n_abil::Fx &f : r.fx)
    {
        if (f.sid == "FxD")
            CHECK(f.type == "Damage" && std::fabs(f.chance - 0.25) < 1e-9, "FxD %s %g", f.type.c_str(), f.chance);
        else
            CHECK(f.type == "Composite" && std::fabs(f.chance - 1.0) < 1e-9, "FxP %s %g", f.type.c_str(), f.chance);
    }
    CHECK(std::fabs(r.gapS - 1.0) < 1e-6, "the smallest cooldown of a shared montage (one has none): %g", r.gapS);
    // nabil bit 1 leaves the damage effect out and counts it, bit 2 alone leaves the plain one out.
    r = s2n_abil::resolve(t, pk("/Game/A/M6.M6"), s2n_abil::kFxPlain);
    CHECK(r.why == Why::ok && r.fx.size() == 1 && r.fx[0].sid == "FxP" && r.dmgSkipped == 1, "plain only (%zu, %zu)",
          r.fx.size(), r.dmgSkipped);
    // Bit 2 means "also the damage effects": it implies bit 1, so 2 and 3 are the same.
    for (int mask : {s2n_abil::kFxDamage, s2n_abil::kFxDamage | s2n_abil::kFxPlain})
    {
        r = s2n_abil::resolve(t, pk("/Game/A/M6.M6"), mask);
        CHECK(r.why == Why::ok && r.fx.size() == 2 && has(r.fx, "FxP") && has(r.fx, "FxD") && r.dmgSkipped == 0,
              "nabil=%d relays plain and damage effects (%zu)", mask, r.fx.size());
    }
    // Chance rolls: a fractional chance is rolled, 1 always lands.
    CHECK(s2n_abil::chance_hit(1.0, 0.999) && s2n_abil::chance_hit(0.5, 0.49) && !s2n_abil::chance_hit(0.5, 0.5) &&
              !s2n_abil::chance_hit(0.25, 0.9),
          "chance roll");
    // Cooldown gap: the ability's own cooldown when longer than 1 s, never above the cap.
    t.add("/Game/A/M7.M7", "R7", "type", "Roar");
    t.add("/Game/A/M7.M7", "R7", "fx", "Fx");
    t.add("/Game/A/M7.M7", "R7", "cd", "18");
    t.add("/Game/A/M8.M8", "R8", "type", "Roar");
    t.add("/Game/A/M8.M8", "R8", "fx", "Fx");
    t.add("/Game/A/M8.M8", "R8", "cd", "6000");
    t.add("/Game/A/M9.M9", "R9", "type", "Roar");
    t.add("/Game/A/M9.M9", "R9", "fx", "Fx");
    t.add("/Game/A/M9.M9", "R9", "cd", "0.2");
    CHECK(std::fabs(s2n_abil::resolve(t, pk("/Game/A/M7.M7")).gapS - 18) < 1e-6 &&
              std::fabs(s2n_abil::resolve(t, pk("/Game/A/M8.M8")).gapS - s2n_abil::kMaxGapS) < 1e-6 &&
              std::fabs(s2n_abil::resolve(t, pk("/Game/A/M9.M9")).gapS - 1.0) < 1e-6,
          "cooldown gap, cap and floor");
}

static void t_gates(const s2n_abil::Table &t)
{
    const s2n_abil::Resolved psy = s2n_abil::resolve(t, pk(kFaust));
    // Distance.
    CHECK(s2n_abil::client_gate(true, true, psy, true, 9999, false) == Why::ok, "in range");
    CHECK(s2n_abil::client_gate(true, true, psy, true, 10001, false) == Why::out_of_range, "out of range");
    // A psy strike needs the player in sight of the caster; there is no facing requirement.
    CHECK(psy.los, "psy strike needs a line of sight");
    CHECK(s2n_abil::client_gate(true, true, psy, true, 500, true) == Why::occluded, "behind a wall");
    CHECK(s2n_abil::client_gate(true, true, psy, true, 500, false) == Why::ok, "in sight");
    // Caster and pawn.
    CHECK(s2n_abil::client_gate(true, true, psy, false, 500, false) == Why::unknown_caster, "unknown caster");
    CHECK(s2n_abil::client_gate(true, true, psy, true, -1, false) == Why::no_player, "no pawn");
    // The damage relay's apply gate (damage-in off, dead hold, spawn protection, downed) holds a cast back.
    CHECK(s2n_abil::client_gate(true, false, psy, true, 500, false) == Why::gate, "apply gate closed");
    // A roar that sees through occluders needs no line of sight.
    s2n_abil::Table rt;
    rt.add("/Game/R/M.M", "RoarX", "type", "Roar");
    rt.add("/Game/R/M.M", "RoarX", "fx", "Fx");
    rt.add("/Game/R/M.M", "RoarX", "dmax", "3000");
    const s2n_abil::Resolved roar = s2n_abil::resolve(rt, pk("/Game/R/M.M"));
    CHECK(!roar.los && s2n_abil::client_gate(true, true, roar, true, 2999, true) == Why::ok, "open roar ignores walls");
    CHECK(s2n_abil::client_gate(true, true, roar, true, 3001, false) == Why::out_of_range, "roar radius");
    // The ability's own gate failures pass through.
    CHECK(s2n_abil::client_gate(true, true, s2n_abil::resolve(t, pk(kBloodsuckerClaw)), true, 100, false) == Why::type,
          "type skip");
}

static void t_flag_off(const s2n_abil::Table &t)
{
    const s2n_abil::Resolved psy = s2n_abil::resolve(t, pk(kFaust));
    CHECK(s2n_abil::host_gate(true, psy, true) == Why::ok, "host sends");
    CHECK(s2n_abil::host_gate(false, psy, true) == Why::off, "nabil=0: host sends nothing");
    CHECK(s2n_abil::client_gate(false, true, psy, true, 100, false) == Why::off, "nabil=0: client applies nothing");
    CHECK(s2n_abil::host_gate(true, psy, false) == Why::not_aimed, "not aimed at a peer");
    CHECK(s2n_abil::host_gate(true, s2n_abil::resolve(t, pk(kBloodsuckerClaw)), true) == Why::type,
          "melee attack is not relayed");
}

struct Fakes
{
    bool applyOk = true, known = true, hasPlayer = true, blocked = false;
    double px = 0, py = 0, pz = 0, rollV = 0.0;
    int gateCalls = 0, traceCalls = 0;
    std::vector<std::string> applied;
    s2n_abil::Ports ports()
    {
        s2n_abil::Ports p;
        p.applyOk = [this] {
            ++gateCalls;
            return applyOk;
        };
        p.casterKnown = [this](int32_t) { return known; };
        p.player = [this](double &x, double &y, double &z) {
            x = px;
            y = py;
            z = pz;
            return hasPlayer;
        };
        p.blocked = [this](const s2n_abil::Cast &, double, double, double) {
            ++traceCalls;
            return blocked;
        };
        p.applyFx = [this](const std::string &sid) {
            applied.push_back(sid);
            return true;
        };
        p.roll = [this] { return rollV; };
        return p;
    }
};

// The receive path end to end with a fake engine: the apply gate, range, sight, caster and the chance roll.
static void t_process(const s2n_abil::Table &t)
{
    s2n_abil::Cast c;
    c.seq = 1;
    c.uid = 7;
    c.x = 1000;
    c.montage = pk(kFaust);
    Fakes f;
    s2n_abil::Outcome o = s2n_abil::process(t, f.ports(), c, 1);
    CHECK(o.why == Why::ok && f.applied.size() == 2 && f.gateCalls == 1 && f.traceCalls == 1 && o.dist == 1000,
          "faust strike applies (%s, %zu)", s2n_abil::why_name(o.why), f.applied.size());
    // The damage relay's apply gate (downed, dead hold, spawn protection, dmgin off) holds every effect back.
    Fakes g;
    g.applyOk = false;
    o = s2n_abil::process(t, g.ports(), c, 1);
    CHECK(o.why == Why::gate && g.applied.empty() && g.gateCalls == 1, "closed gate applies nothing (%s)",
          s2n_abil::why_name(o.why));
    Fakes w;
    w.blocked = true;
    o = s2n_abil::process(t, w.ports(), c, 1);
    CHECK(o.why == Why::occluded && w.applied.empty(), "behind a wall");
    Fakes u;
    u.known = false;
    CHECK(s2n_abil::process(t, u.ports(), c, 1).why == Why::unknown_caster && u.applied.empty(), "unknown caster");
    Fakes n;
    n.hasPlayer = false;
    CHECK(s2n_abil::process(t, n.ports(), c, 1).why == Why::no_player && n.applied.empty(), "no pawn");
    Fakes far;
    far.px = -10000;
    CHECK(s2n_abil::process(t, far.ports(), c, 1).why == Why::out_of_range && far.applied.empty(), "too far");
    Fakes off;
    CHECK(s2n_abil::process(t, off.ports(), c, 0).why == Why::off && off.applied.empty() && off.gateCalls == 0,
          "nabil=0 does nothing");
    // A fractional chance is rolled per effect.
    s2n_abil::Table ct;
    ct.add("/Game/C/M.M", "RoarC", "type", "Roar");
    ct.add("/Game/C/M.M", "RoarC", "fx", "Always,Half");
    ct.add("/Game/C/M.M", "RoarC", "ft", "Composite,Composite");
    ct.add("/Game/C/M.M", "RoarC", "fc", "1,0.5");
    s2n_abil::Cast cc;
    cc.uid = 1;
    cc.montage = pk("/Game/C/M.M");
    Fakes lo;
    lo.rollV = 0.4;
    o = s2n_abil::process(ct, lo.ports(), cc, 1);
    CHECK(o.applied == 2 && o.missed == 0, "roll under the chance lands (%d/%d)", o.applied, o.missed);
    Fakes hi;
    hi.rollV = 0.6;
    o = s2n_abil::process(ct, hi.ports(), cc, 1);
    CHECK(o.applied == 1 && o.missed == 1 && hi.applied[0] == "Always", "roll over the chance misses (%d/%d)",
          o.applied, o.missed);
}

static void t_resend()
{
    int a = 0, b = 0;
    // A section, play-rate, loop or overlay bump keeps the same montage object: not a cast.
    CHECK(!s2n_abil::montage_started(&a, &a), "same montage after a sequence bump is not a new cast");
    CHECK(s2n_abil::montage_started(nullptr, &a), "first montage");
    CHECK(s2n_abil::montage_started(&a, &b), "another montage");
    CHECK(!s2n_abil::montage_started(&a, nullptr), "montage ended");
    // Replayed after it ended: a new cast.
    CHECK(s2n_abil::montage_started(nullptr, &a), "replay after the montage ended");
}

static void t_rate()
{
    s2n_abil::RateGate g;
    CHECK(g.allow(7, "m1", 10.0), "first cast");
    CHECK(!g.allow(7, "m1", 10.5), "same caster and montage within 1 s");
    CHECK(!g.allow(7, "m1", 10.99), "still inside the gap");
    CHECK(g.allow(7, "m1", 11.0), "after the gap");
    CHECK(g.allow(8, "m1", 11.1), "another caster");
    CHECK(g.allow(7, "m2", 11.1), "another montage of the same caster");
    // The ability's cooldown is the gap when it is longer than 1 s.
    CHECK(g.allow(9, "psy", 20.0, 18.0), "psy first cast");
    CHECK(!g.allow(9, "psy", 30.0, 18.0), "a second strike inside the cooldown");
    CHECK(!g.allow(9, "psy", 37.9, 18.0), "still inside the cooldown");
    CHECK(g.allow(9, "psy", 38.0, 18.0), "after the cooldown");
    g.clear();
    CHECK(g.allow(7, "m1", 11.2), "cleared");
}

static void t_wire()
{
    s2n_abil::Outbox o;
    CHECK(o.push(1.0, 42, "~A/B", 100.4, -200.6, 5.0), "push");
    CHECK(!o.push(1.0, 42, "a,b", 0, 0, 0) && !o.push(1.0, 42, "a;b", 0, 0, 0) && !o.push(1.0, 42, "", 0, 0, 0),
          "separators and empty paths stay off the wire");
    std::string w = o.emit(1.1);
    CHECK(w == "1,42,100,-201,5,~A/B", "wire %s", w.c_str());
    // Re-sent for the keep window, then gone.
    CHECK(o.emit(1.5) == w, "repeated inside the window");
    CHECK(o.emit(1.7).empty(), "expired");
    o.push(2.0, 43, "~C", 0, 0, 0);
    o.push(2.0, 44, "~D", 1, 2, 3);
    std::vector<s2n_abil::Cast> p = s2n_abil::parse(o.emit(2.1));
    CHECK(p.size() == 2 && p[0].seq == 2 && p[0].uid == 43 && p[0].montage == "~C" && p[1].seq == 3 && p[1].uid == 44 &&
              p[1].x == 1 && p[1].y == 2 && p[1].z == 3,
          "round trip (%zu)", p.size());
    // The queue is bounded: the oldest cast goes first.
    s2n_abil::Outbox q;
    for (int i = 0; i < 12; ++i)
        q.push(5.0, 100 + i, "~M", 0, 0, 0);
    p = s2n_abil::parse(q.emit(5.0));
    CHECK(p.size() == s2n_abil::kQueueCap && p.front().uid == 104 && p.back().uid == 111, "queue cap (%zu)", p.size());
    // Garbage is skipped, good entries survive.
    p = s2n_abil::parse("x,1,2,3,4,~M;5,6,7,8,9,~N;1,2,3;0,1,2,3,4,~Z;7,8,9,10,11,");
    CHECK(p.size() == 1 && p[0].seq == 5 && p[0].montage == "~N", "tolerant parse (%zu)", p.size());
    // Repeats of one cast apply once; the number is forgotten later.
    s2n_abil::Seen s;
    CHECK(s.fresh(9, 10.0) && !s.fresh(9, 10.2) && !s.fresh(9, 10.6), "repeat dropped");
    CHECK(s.fresh(10, 10.6), "next cast");
    CHECK(s.fresh(9, 15.5), "sequence numbers expire");
    // A view reset clears the queue but not the numbering: the first casts after it are not repeats of casts the
    // joiner applied seconds ago.
    s2n_abil::Outbox r;
    s2n_abil::Seen seen;
    r.push(1.0, 1, "~M", 0, 0, 0);
    r.push(1.0, 2, "~M", 0, 0, 0);
    for (const s2n_abil::Cast &c : s2n_abil::parse(r.emit(1.0)))
        CHECK(seen.fresh(c.seq, 1.0), "applied before the reset");
    r.clear();
    CHECK(r.emit(1.1).empty(), "reset clears the queue");
    r.push(2.0, 3, "~M", 0, 0, 0);
    p = s2n_abil::parse(r.emit(2.0));
    CHECK(p.size() == 1 && p[0].seq == 3 && seen.fresh(p[0].seq, 2.0), "a cast after the reset is applied (seq %u)",
          p.empty() ? 0u : p[0].seq);
}

int main()
{
    s2n_abil::Table t;
    int rows = 0;
    if (!load(t, "../../data/nat_abilities.tsv", rows))
    {
        std::printf("FAIL cannot read ../../data/nat_abilities.tsv\n");
        return 1;
    }
    t_table(t, rows);
    t_templates(t);
    t_classes();
    t_lookup(t);
    t_synthetic();
    t_gates(t);
    t_flag_off(t);
    t_process(t);
    t_resend();
    t_rate();
    t_wire();
    std::printf("test_nat_abil: ok=%d fail=%d\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
