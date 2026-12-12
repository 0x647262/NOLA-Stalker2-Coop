#include "s2m_bodies_logic.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>

namespace lg = m01::lg;

static int g_fail = 0;
#define CHECK(c, msg)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL %s\n", msg);                                                                             \
            g_fail++;                                                                                                  \
        }                                                                                                              \
    } while (0)

static bool near(double a, double b)
{
    return std::fabs(a - b) < 1e-9;
}

int main()
{
    // F2 crouch: the target capsule shrinks by the drop and the mesh lifts by the same amount, so the
    // feet stay planted while the head/torso hit volume comes down with the remote player.
    lg::CrouchPose stand = lg::tgt_crouch_pose(88.0, 40.0, false);
    CHECK(near(stand.hh, 88.0) && near(stand.mesh_dz, 0.0) && !stand.clamped, "standing keeps base capsule");

    lg::CrouchPose crouch = lg::tgt_crouch_pose(88.0, 40.0, true);
    CHECK(near(crouch.hh, 48.0) && near(crouch.mesh_dz, 40.0) && !crouch.clamped, "crouch shrinks capsule by drop");
    CHECK(near(crouch.hh + crouch.mesh_dz, 88.0), "crouch mesh offset keeps feet on the ground");

    lg::CrouchPose back = lg::tgt_crouch_pose(88.0, 40.0, false);
    CHECK(near(back.hh, stand.hh) && near(back.mesh_dz, stand.mesh_dz), "uncrouch restores the stand pose");

    lg::CrouchPose clamp = lg::tgt_crouch_pose(60.0, 100.0, true);
    CHECK(near(clamp.hh, 30.0) && clamp.clamped, "oversized drop clamps to half the capsule");
    CHECK(near(clamp.mesh_dz, 30.0), "clamped crouch mesh offset tracks the real shrink");

    lg::CrouchPose noDrop = lg::tgt_crouch_pose(88.0, 0.0, true);
    CHECK(near(noDrop.hh, 88.0) && near(noDrop.mesh_dz, 0.0), "no drop leaves the capsule alone");

    lg::CrouchPose noBase = lg::tgt_crouch_pose(0.0, 40.0, true);
    CHECK(near(noBase.hh, 0.0) && near(noBase.mesh_dz, 0.0), "unknown base capsule is not guessed");

    // F8 gate: our own body proxies (visual puppet + co-located hit target) never block the prompt.
    CHECK(!lg::wd_other_actor(false, false, false, false, false, false), "empty reticle is not another actor");
    CHECK(!lg::wd_other_actor(true, true, false, false, false, false), "target proxy is our own body");
    CHECK(!lg::wd_other_actor(false, false, true, true, false, false), "hit-proxy actor is our own body");
    CHECK(!lg::wd_other_actor(false, false, false, false, true, true), "wounded hold owner is our own body");
    CHECK(lg::wd_other_actor(true, false, false, false, false, false), "third-party interaction target blocks");
    CHECK(lg::wd_other_actor(false, false, true, false, false, false), "third-party interacted actor blocks");
    CHECK(lg::wd_other_actor(false, false, false, false, true, false), "third-party component owner blocks");

    // Downed-peer prompt ownership.
    CHECK(lg::wd_prompt_show(true, true, true, false), "matched wounded pawn wins over any other actor");
    CHECK(lg::wd_prompt_show(true, false, false, false), "matched wounded pawn wins without a visible view");
    CHECK(!lg::wd_prompt_show(false, false, false, true), "no match and no reach is not ours");
    CHECK(!lg::wd_prompt_show(false, true, true, true), "reach but another actor holds the reticle");
    CHECK(!lg::wd_prompt_show(false, true, false, false), "reach but the prompt is not on screen");
    CHECK(lg::wd_prompt_show(false, true, false, true), "reach alone with a visible prompt is ours");

    // Hit proxy collision: a bullet can only resolve a bone when the mesh owns kinematic PhysicsAsset
    // bodies, which needs QueryAndPhysics plus a real profile name - the engine's "Custom" name carries
    // no channel responses, so copying it onto a part changes nothing.
    CHECK(lg::tgt_ce_ok(3), "QueryAndPhysics keeps the kinematic hit bodies");
    CHECK(!lg::tgt_ce_ok(0) && !lg::tgt_ce_ok(1) && !lg::tgt_ce_ok(2), "other modes create no hit bodies");
    CHECK(!lg::tgt_prof_usable(""), "an empty profile name is unusable");
    CHECK(!lg::tgt_prof_usable("nil"), "an unset flag sentinel is unusable");
    CHECK(!lg::tgt_prof_usable("Custom"), "the Custom name carries no channel responses");
    CHECK(!lg::tgt_prof_usable("NoCollision"), "NoCollision creates no bodies");
    CHECK(lg::tgt_prof_usable("CharacterMesh"), "a named project profile is usable");
    CHECK(lg::tgt_prof_choice("Custom", "CharacterMesh") == "CharacterMesh", "the fallback wins over Custom");
    CHECK(lg::tgt_prof_choice("Custom", "") == "", "Custom never becomes the applied profile");
    CHECK(lg::tgt_prof_choice("nil", "nil") == "", "no usable name stays empty");
    CHECK(lg::tgt_prof_choice("", "CharacterMesh") == "CharacterMesh", "a missing reference falls back");
    // The setup resolves the fallback once, before the parts are touched, and that resolved name is
    // what every mesh component receives; resolving it again must not change the applied profile.
    CHECK(lg::tgt_prof_usable(lg::tgt_prof_choice("Custom", "CharacterMesh")),
          "a configured fallback arms the apply pass");
    CHECK(lg::tgt_prof_choice(lg::tgt_prof_choice("Custom", "CharacterMesh"), "CharacterMesh") == "CharacterMesh",
          "the applied profile is already final");

    // Channel fallback: every trace a bullet can use is blocked, Pawn stays ignored so the invisible
    // twin can never stop the local player, and vehicle/destructible channels stay passive.
    CHECK(lg::tgt_channel_blocked(0) && lg::tgt_channel_blocked(3) && lg::tgt_channel_blocked(5),
          "world, visibility and physics-body traces hit the proxy");
    CHECK(lg::tgt_channel_blocked(20) && lg::tgt_channel_blocked(31), "custom trace channels still hit the proxy");
    CHECK(!lg::tgt_channel_blocked(2), "the Pawn channel never blocks the local player's capsule");
    CHECK(!lg::tgt_channel_blocked(6) && !lg::tgt_channel_blocked(7), "vehicle and destructible stay ignored");
    CHECK(!lg::tgt_channel_blocked(lg::tgt_interact_channel()),
          "the interaction trace channel never lands on the proxy");

    // Actor-vs-capsule-vs-mesh policy: an actor with collision disabled makes the engine report
    // NoCollision for every component under it, which is what silently emptied the whole bone hitbox.
    // The proxy therefore keeps the actor flag on and drives only the capsule. The capsule is the only
    // blocker the local player meets (the puppet is non-colliding), so it is ON when clear and OFF only
    // while overlapping the player or during a cinematic; actor and mesh stay on in every state so the
    // bone hitboxes survive point-blank overlap.
    lg::TgtCollPolicy clear = lg::tgt_coll_policy(true, false);
    CHECK(clear.actor && clear.capsule && clear.mesh == 3, "clear state: capsule on, actor and mesh hitbox on");
    lg::TgtCollPolicy overlap = lg::tgt_coll_policy(true, true);
    CHECK(overlap.actor && !overlap.capsule && overlap.mesh == 3,
          "overlap/cine state: capsule off, actor and mesh hitbox still on");
    lg::TgtCollPolicy nocoll = lg::tgt_coll_policy(false, false);
    CHECK(!nocoll.actor && nocoll.mesh == 0 && !nocoll.capsule, "collision-off mode clears actor, capsule and mesh");
    CHECK(!lg::tgt_coll_policy(false, true).actor && !lg::tgt_coll_policy(false, true).capsule &&
              lg::tgt_coll_policy(false, true).mesh == 0,
          "collision-off mode ignores the overlap state");
    for (int ch = 0; ch < 32; ch++)
    {
        const int r = lg::tgt_capsule_response(ch);
        CHECK(r == 0 || r == 2, "capsule responses are Ignore or Block");
    }
    CHECK(lg::tgt_capsule_response(2) == 2, "the clear capsule blocks Pawn so the local player cannot walk through");
    CHECK(lg::tgt_capsule_response(lg::tgt_interact_channel()) == 0,
          "the clear capsule ignores the interaction channel so [F] is never hijacked");
    CHECK(lg::tgt_capsule_response(3) == 0 && lg::tgt_capsule_response(4) == 0, "visibility and camera pass through");
    CHECK(lg::tgt_capsule_response(20) == 0 && lg::tgt_capsule_response(31) == 0,
          "game trace channels never stop on the capsule ahead of the bone bodies");
    CHECK(lg::tgt_channel_blocked(3) && lg::tgt_capsule_response(3) == 0,
          "bullet traces resolve on the mesh, not the capsule");
    CHECK(lg::tgt_ce_effective(3, false) == 0, "a disabled actor masks the component's QueryAndPhysics mode");
    CHECK(lg::tgt_ce_effective(3, true) == 3, "an enabled actor reports the real component mode");
    CHECK(lg::tgt_ce_needs_fix(0, true) && lg::tgt_ce_needs_fix(1, true),
          "a mesh that lost its physics mode is re-forced");
    CHECK(!lg::tgt_ce_needs_fix(3, true), "a healthy mesh is not re-forced every sweep");
    CHECK(lg::tgt_ce_needs_fix(3, false), "a masked read still arms the fix path");

    // Pose: mirroring by default, the leader path only on the explicit A/B value, and a clip is never
    // restarted while it is already the right one.
    CHECK(lg::tgt_pose_mode(0) == lg::TgtPoseMode::off, "flag 0 disables posing");
    CHECK(lg::tgt_pose_mode(1) == lg::TgtPoseMode::mirror, "flag 1 mirrors the puppet clip");
    CHECK(lg::tgt_pose_mode(2) == lg::TgtPoseMode::leader, "flag 2 keeps the legacy leader path");
    CHECK(lg::tgt_pose_mode(7) == lg::TgtPoseMode::mirror, "unknown values fall back to mirroring");
    CHECK(lg::tgt_pose_act(false, false, true, true) == lg::TgtPoseAct::play, "the first clip starts");
    CHECK(lg::tgt_pose_act(true, true, true, true) == lg::TgtPoseAct::keep, "the same clip is not restarted");
    CHECK(lg::tgt_pose_act(true, false, true, true) == lg::TgtPoseAct::play, "a new clip replaces the old one");
    CHECK(lg::tgt_pose_act(true, false, false, true) == lg::TgtPoseAct::stop, "a finished clip is stopped");
    CHECK(lg::tgt_pose_act(false, false, false, true) == lg::TgtPoseAct::keep, "nothing to stop without a clip");
    // A hit-react or an anim transition ends the mirrored clip on the proxy while the puppet keeps
    // playing it; keeping a stopped montage would freeze the hit bodies, so it is replayed instead.
    CHECK(lg::tgt_pose_act(true, true, true, false) == lg::TgtPoseAct::play, "a stopped mirror clip is replayed");
    CHECK(lg::tgt_pose_act(true, false, true, false) == lg::TgtPoseAct::play, "an interrupted wanted clip replays");
    CHECK(lg::tgt_pose_act(true, false, false, false) == lg::TgtPoseAct::stop, "a stopped stale clip still stops");

    // Sleep source: a peer lying in bed has its ordinary clip state cleared, so the sleep montage has
    // to become the mirrored clip - at its own fixed rate and on the idle section the puppet uses.
    const lg::TgtPoseSrc sleepSrc = lg::tgt_pose_src(true, true, false, std::nullopt);
    CHECK(sleepSrc.ok && sleepSrc.sleep, "a sleeping peer mirrors the sleep montage");
    CHECK(near(sleepSrc.rate, 1.0) && sleepSrc.section && std::strcmp(sleepSrc.section, "idle_a") == 0,
          "the sleep montage plays at its own rate on its idle section");
    CHECK(!lg::tgt_pose_src(true, false, true, 2.0).ok, "no sleep montage means nothing to mirror");
    const lg::TgtPoseSrc clipSrc = lg::tgt_pose_src(false, true, true, 0.75);
    CHECK(clipSrc.ok && !clipSrc.sleep && near(clipSrc.rate, 0.75) && !clipSrc.section,
          "a standing peer mirrors the puppet clip at the puppet rate");
    CHECK(!lg::tgt_pose_src(false, false, false, std::nullopt).ok, "no puppet clip means nothing to mirror");
    CHECK(near(lg::tgt_pose_src(false, false, true, std::nullopt).rate, 1.0), "an unknown rate plays at 1x");

    // A uid outlives its pawn (body_remove/view_gone only clear the pawn), so it is reported
    // only while the pawn is valid, and the cgcmc keep list never pins a dead body's uid.
    CHECK(!lg::live_uid(std::optional<int64_t>(77), false), "a uid with an invalid pawn is not live");
    CHECK(lg::live_uid(std::optional<int64_t>(77), true) == std::optional<int64_t>(77),
          "a uid with a valid pawn is live");
    CHECK(!lg::live_uid(std::nullopt, true), "no uid stays no uid");
    {
        lg::KeepBody bodies[4] = {{true, 10}, {false, 11}, {true, std::nullopt}, {true, 0}};
        uint32_t out[8];
        size_t n = lg::keep_uid_collect(bodies, 4, out, 8);
        CHECK(n == 1 && out[0] == 10, "keep list holds only valid pawns with a positive uid");
        // view_gone resets the view's bodies (pawn gone); the republish must drop the stale uids.
        bodies[0] = lg::KeepBody{};
        bodies[3] = lg::KeepBody{};
        CHECK(lg::keep_uid_collect(bodies, 4, out, 8) == 0, "keep list is empty once the pawns are gone");
        lg::KeepBody many[5] = {{true, 1}, {true, 2}, {true, 3}, {true, 4}, {true, 5}};
        CHECK(lg::keep_uid_collect(many, 5, out, 3) == 3 && out[2] == 3, "keep list is capped");
    }

    // Registered own-body checks that call back into is_own_body: a module already on the stack is
    // skipped (a cycle ends), every other module still runs (the legitimate nested path keeps its
    // loot-body check).
    {
        enum class Mod : unsigned char
        {
            x0,
            items,
            pop,
            lock
        };
        using Check = std::function<bool(int)>;
        std::vector<std::pair<Mod, Check>> reg;
        uint32_t active = 0;
        int reentries = 0, nest = 0, maxNest = 0;
        std::function<bool(int, std::initializer_list<Mod>)> isOwn = [&](int r, std::initializer_list<Mod> skip) {
            bool re = false;
            ++nest;
            maxNest = std::max(maxNest, nest);
            const bool own = lg::own_body_run(active, re, [&] { return r == 1; }, reg, skip, r);
            --nest;
            reentries += re ? 1 : 0;
            return own;
        };
        int itemsRuns = 0, popRuns = 0, lockRuns = 0;
        reg.push_back({Mod::pop, [&](int r) {
                           ++popRuns;
                           // as pop's vend build does: ask again without pop and x0
                           return isOwn(r, {Mod::pop, Mod::x0});
                       }});
        reg.push_back({Mod::items, [&](int r) {
                           ++itemsRuns;
                           return r == 100;
                       }});

        CHECK(isOwn(100, {}), "the loot-body check still runs on the nested path from another module");
        CHECK(reentries == 0 && active == 0 && popRuns == 1 && itemsRuns == 1,
              "the legitimate nested path is not a re-entry and releases its modules");
        CHECK(!isOwn(2, {}) && reentries == 0 && itemsRuns == 3, "a non-own body walks every module once per level");
        CHECK(isOwn(1, {}) && popRuns == 2 && active == 0, "structural checks answer before any registered check");

        // True cycle: pop's check re-enters with no skip list, so pop reappears on its own stack.
        reg.clear();
        popRuns = itemsRuns = 0;
        reentries = 0;
        nest = maxNest = 0;
        reg.push_back({Mod::pop, [&](int r) {
                           ++popRuns;
                           return isOwn(r, {});
                       }});
        reg.push_back({Mod::items, [&](int r) {
                           ++itemsRuns;
                           return r == 100;
                       }});
        CHECK(!isOwn(2, {}), "a self re-entering check terminates and reports not-own");
        CHECK(popRuns == 1 && maxNest == 2 && reentries == 1 && active == 0,
              "the cycle is cut at the second level, reported once, and the mask is restored");
        CHECK(isOwn(100, {}) && active == 0, "a cycle through pop still lets the other modules answer");

        // Two modules calling each other: lock -> items -> lock must also end.
        reg.clear();
        itemsRuns = lockRuns = 0;
        reentries = 0;
        nest = maxNest = 0;
        reg.push_back({Mod::lock, [&](int r) {
                           ++lockRuns;
                           return isOwn(r, {});
                       }});
        reg.push_back({Mod::items, [&](int r) {
                           ++itemsRuns;
                           return isOwn(r, {});
                       }});
        CHECK(!isOwn(2, {}), "mutually re-entering checks terminate");
        CHECK(maxNest <= 3 && lockRuns == 2 && itemsRuns == 2 && reentries >= 1 && active == 0,
              "mutual re-entry stays bounded and restores the mask");
    }

    std::printf(g_fail ? "FAILED\n" : "OK\n");
    return g_fail ? 1 : 0;
}
