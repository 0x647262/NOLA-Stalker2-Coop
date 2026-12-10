#include "s2m_bodies_logic.h"

#include <cmath>
#include <cstdio>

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

    std::printf(g_fail ? "FAILED\n" : "OK\n");
    return g_fail ? 1 : 0;
}
