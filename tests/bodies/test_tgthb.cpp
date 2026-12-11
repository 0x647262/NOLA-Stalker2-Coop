#include "s2m_bodies_logic.h"

#include <cmath>
#include <cstdio>
#include <cstring>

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
    // The proxy therefore keeps the actor flag on and switches off only the capsule; that capsule is
    // what would otherwise shove the local player or answer an interaction trace.
    lg::TgtCollPolicy hit = lg::tgt_coll_policy(true);
    CHECK(hit.actor && hit.capsule == 0 && hit.mesh == 3, "hit proxy keeps actor collision, disables only the capsule");
    lg::TgtCollPolicy nocoll = lg::tgt_coll_policy(false);
    CHECK(!nocoll.actor && nocoll.mesh == 0 && nocoll.capsule == 0, "collision-off mode clears actor and mesh");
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

    std::printf(g_fail ? "FAILED\n" : "OK\n");
    return g_fail ? 1 : 0;
}
