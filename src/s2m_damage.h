#pragma once
#include <functional>
#include <string>
#include <vector>
#include "s2x.h"

namespace s2m::damage
{
struct FfBody
{
    int view = 0;
    int pid = 0;
    x0::Ref body;
    bool puppet = false;
};
struct FfHit
{
    int view = 0;
    int pid = 0;
    bool puppet = false;
    double f[5] = {};
    int ty = 0, src = 0, b7a = 0, b7b = 0;
    int64_t bn = 0;
    double v[6] = {};
    std::string bone;
};
struct MdHit
{
    int64_t uid = 0;
    double f[5] = {};
    int ty = 0, src = 0, b7a = 0, b7b = 0;
    int64_t bn = 0;
    double v[6] = {};
    std::string bone;
    int64_t shotSeq = -1;
};
struct HeldWpn
{
    std::string sid;
    std::string ammoSid;
    uint8_t ammoType = 0;
    uint8_t cal = 0;
    int rounds = 0;
    uint8_t mode = 0;
    float dur = 0.f;
    bool hasAmmo = false;
};
struct Links
{
    std::function<bool(const x0::Ref &npc)> shot_deny;
    std::function<bool()> nd_dead;
    std::function<bool()> host_cine;
    // The running host scene is a camera-locked cutscene. Unset reads as true: every hit is refused for the scene.
    std::function<bool()> cine_camera;
    // The NPC the host is interacting with (its dialogue partner); null when none.
    std::function<x0::Ref()> scene_partner;
    std::function<bool()> cine_frozen;
    std::function<bool()> nd_on;
    std::function<int(double &)> last_cause;
    std::function<bool()> god_other;
    std::function<bool(const std::string &sid)> item_take;
    std::function<bool(const std::string &sid)> item_give;
    std::function<std::string()> item_refresh;
    std::function<void()> die_follow;
    std::function<void(bool on, const std::vector<FfBody> &bodies)> ff_bodies;
    std::function<std::vector<FfHit>()> ff_take;
    std::function<int(const x0::Ref &pawn, const FfHit &hit)> ff_apply;
    std::function<std::string(bool &any)> ff_stat;
    std::function<void(bool on)> md_cfg;
    std::function<std::vector<MdHit>()> md_take;
    std::function<x0::Ref(int64_t uid)> md_find;
    std::function<bool(int view, int64_t uid)> md_replicated;
    std::function<int(const x0::Ref &npc, const MdHit &hit, int64_t atk)> md_apply;
    std::function<std::string(bool &any)> md_stat;
    std::function<bool(const x0::Ref &pawn, HeldWpn &out)> held_weapon;
    // Measured link RTT in seconds to the peer; unset or <= 0 means unknown.
    std::function<double()> link_rtt_s;
};
Links &links();

double revive_start_at();
void protect_until(double t);
void down_until(double t);
void respawn_reset(double protect_t);
// Both-down game-over debounce: a both-down state must hold this long before the host raises it. max(0.5, 2*rtt).
double alldown_debounce_s(double rtt_s);
// Recent-shot window for pairing an MD hit with a shot: an unsequenced hit (shotSeq <= 0) only pairs with a shot fired
// within 0.25 s, so an older shot's ray is never reused and the hit defers onto the incoming @shots instead.
double md_pair_window_s(int64_t shotSeq, double win);
// Revive ack restate hold: never shorter than the reviver's ack timeout, so a lost ack cannot refund a medkit.
double rv_ack_timeout_s();

bool remote_life(char &st, double &hp, double &mx);
bool remote_down();
bool remote_life(int view, char &st, double &hp, double &mx);
bool remote_down(int view);
bool local_downed();
bool life_frozen_now();
bool life_god_now();
bool go_latched();
double go_until();
double last_shot_heard();
int shots_heard();
// Timestamp of the last shot fired by a local player weapon. Unconditional: not gated on tgtsafe/tgtdiag, and never
// set by NPC fire. The anomaly transmit gate uses this to keep an anomaly a gunshot tripped instead of dropping it
// as out of range.
double last_local_shot();

bool route_nd();
bool nd_send_allowed();
bool nd_send_allowed(int view);
bool nd_apply_allowed();
void nd_sent(double amount);
// A new hit on a view's target body reached the host's #ND emitter. Latched for the damage tick, which flinches the
// view's puppet away from the attacker; safe to call from the emitter's thread.
void nd_hit(int view, uint32_t atk, double dmg, const char *bone);
void nd_applied(double amount, double hp0, double hp1);

// Mutant vs human classification used by damage.repfoe / aggro attribution.
// `full` is an x0::full_name() class path. Human archetypes are the
// data/nat_classes.tsv kind=human set; every other mutant archetype
// (BP_AI_E_Poltergeist_C, BP_AI_Snork_C, RatSwarm, ...) returns true.
bool mutant_class(const std::string &full);

// Game-over reset on a pawn swap: `prev` is the pawn held before the swap. A save reload destroys that pawn, so
// Ref::valid() already reads false for it; the handle is tested instead.
inline bool should_clear_go_on_pawn_swap(const x0::Ref &prev, bool isHost) noexcept
{
    return (prev.raw != nullptr || prev.idx >= 0) && isHost;
}
} // namespace s2m::damage

extern "C" bool s2m_damage_life_frozen();
extern "C" bool s2m_damage_god_held();
extern "C" void s2m_damage_nd_hit(int view, uint32_t atk, double dmg, const char *bone);
extern "C" bool s2m_life_gm_keep(bool on);
extern "C" int s2m_life_god_bits(uint64_t pawn);
extern "C" int s2m_life_knock(uint64_t pawn, int on);
extern "C" int s2m_life_kdhold(uint64_t pawn, int on);
extern "C" double s2m_life_kdout_left(uint64_t pawn);
extern "C" double s2m_life_lowhp();
extern "C" void s2m_downview_unload();
extern "C" bool s2m_life_load_block(bool on);
extern "C" void s2m_life_load_bypass(bool on);
extern "C" int s2m_life_load_tries();
extern "C" int s2m_life_load_hidden(int *builds);
extern "C" int s2m_load_begins(char *guid33);
