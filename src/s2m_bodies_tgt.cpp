#include "s2m_bodies_internal.h"

namespace s2m_bodies
{
namespace detail
{

void tg_note(const char *why, double hp)
{
    Body &T = V().tgt;
    T.cyc.push_back(Cyc{x0::now(), why, hp});
    if (T.cyc.size() > 10)
        T.cyc.pop_front();
    T.cycN++;
    if (T.cycN <= 20 || T.cycN % 50 == 0)
        LOG(fmt("body.tgtcyc why=%s hp=%.1f count=%d", lf_quote(why).c_str(), hp, T.cycN));
}
void tg_park(const char *why)
{
    Body &T = V().tgt;
    if (FL("tgtpark", 0) != 1)
        return;
    if (!T.parkOn)
    {
        T.parkOn = why;
        tg_note((std::string("parked:") + why).c_str(), -1);
    }
    if (T.ref)
        T.parkDrop++;
    T.ref.reset();
}
void tg_back()
{
    Body &T = V().tgt;
    if (T.parkOn)
    {
        T.parkOn.reset();
        tg_note("return", -1);
    }
}

void tgt_pose_clear(Body &T, const char *why)
{
    Ref ai = pm_ai(T);
    const bool hadMirror = valid(T.tgtMon) || !T.tgtOv.empty();
    if (valid(T.tgtMon))
    {
        if (valid(ai))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", T.tgtMon).run();
        T.tgtMon.reset();
        T.tgtMonAI = 0;
    }
    for (auto &kv : T.tgtOv)
    {
        if (valid(ai) && valid(kv.second.mon))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", kv.second.mon).run();
    }
    T.tgtOv.clear();
    const bool hadLeader = T.tgtPoseFor.valid();
    if (hadLeader)
    {
        Ref tm = valid(T.pawn) ? pref(T.pawn, "Mesh") : T.tgtPoseMesh;
        if (valid(tm))
            Call(tm, L"SetLeaderPoseComponent")
                .o(L"NewLeaderBoneComponent", Ref{})
                .b(L"bForceUpdate", true)
                .b(L"bInFollowerShouldTickPose", true)
                .run();
    }
    T.tgtPoseFor.reset();
    T.tgtPoseMesh.reset();
    const bool had = hadMirror || hadLeader || T.tgtPoseOk;
    T.tgtPoseOk = false;
    if (had)
        LOG(std::string("body.target_pose on=0 why=") + why);
}

int g_hitN = 0;
std::optional<double> hit_rel(const Ref &pawn, std::string &why)
{
    Ref ai;
    uint8_t e = 0;
    for (const Ref &c : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
    {
        if (!valid(c))
            continue;
        Ref a = ocall(c, L"GetAnimInstance");
        if (valid(a) && x0::prop<uint8_t>(a, "HitData.HitAnimDirection", e))
        {
            ai = a;
            break;
        }
    }
    float hd = 0, cd = 0;
    bool he = valid(ai);
    bool hdok = he && x0::prop<float>(ai, "HitData.HitDirection", hd);
    bool cdok = he && x0::prop<float>(ai, "HitData.CalculatedHitDirection", cd);
    why = fmt("enum=%s dir=%s calc=%s", he ? lg::inum(e).c_str() : "nil", hdok ? num(hd).c_str() : "nil",
              cdok ? num(cd).c_str() : "nil");
    int src = (int)FL("pahitsrc", 1);
    if (src == 1 && he)
        return lg::hit_enum_deg(e);
    if (src == 2 && hdok)
        return (double)hd;
    if (src == 3 && cdok)
        return (double)cd;
    return std::nullopt;
}
void hit_tgt(Body &P, const Body &T, const lg::RSnap &r, double amount, double now,
             const std::optional<double> &relO = std::nullopt, int zoneO = -1)
{
    if (!lg::hit_big(C, amount))
    {
        if (!lg::hit_gate(C, P.hitAt, amount, now, FL("pahitltcd", 0.4)))
            return;
        Rot tr;
        std::string why;
        auto rel = relO ? relO : hit_rel(T.pawn, why);
        uint8_t zone = 1;
        if (zoneO >= 0)
            zone = (uint8_t)zoneO;
        else
        {
            Ref tai = pm_ai(T);
            if (valid(tai))
                x0::prop<uint8_t>(tai, "HitData.LastHittedBodyPart", zone);
        }
        const char *side = (rel && rot(T.pawn, tr) && r.yaw) ? lg::hit_partner(*rel, tr.yaw, *r.yaw) : nullptr;
        std::string id = side ? lg::hit_light_id(zone, side) : std::string();
        if (side)
        {
            P.hitSeq = P.hitSeq % 999 + 1;
            P.hitTok = id + lg::inum(P.hitSeq);
        }
        g_hitN++;
        if (g_hitN <= 50 || g_hitN % 50 == 0)
            LOG(fmt("body.anim_tgt_hit kind=light dmg=%.1f zone=%d side=%s tok=%s %s n=%d", amount, (int)zone,
                    side ? side : "nil", side ? P.hitTok->c_str() : "none", why.c_str(), g_hitN));
        return;
    }
    if (!lg::hit_gate(C, P.hitAt, amount, now))
        return;
    std::string why;
    Rot tr;
    auto rel = relO ? relO : hit_rel(T.pawn, why);
    bool hr = rot(T.pawn, tr);
    const char *side = (rel && hr && r.yaw) ? lg::hit_partner(*rel, tr.yaw, *r.yaw) : nullptr;
    if (side)
    {
        P.hitSeq = P.hitSeq % 999 + 1;
        P.hitTok = std::string("g") + side + lg::inum(P.hitSeq);
    }
    g_hitN++;
    if (g_hitN <= 50 || g_hitN % 50 == 0)
        LOG(fmt("body.anim_tgt_hit kind=heavy dmg=%.1f side=%s tok=%s %s tgt_yaw=%s peer_yaw=%s src=%d n=%d", amount,
                side ? side : "nil", P.hitTok && side ? P.hitTok->c_str() : "none", why.c_str(),
                hr ? num(tr.yaw).c_str() : "nil", r.yaw ? num(*r.yaw).c_str() : "nil", (int)FL("pahitsrc", 1), g_hitN));
}
void tgt_still(Body &T)
{
    Ref ai = pm_ai(T);
    if (FL("tgtstill", 1) != 1)
    {
        if (T.rmFor.same(T.pawn) && T.rm0 && valid(ai))
        {
            bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)*T.rm0);
            LOG("body.tgt_still ok=" + std::string(tf(ok)) + " act=restore rm=" + lg::inum(*T.rm0));
        }
        T.rmFor.reset();
        T.rm0.reset();
        return;
    }
    if (!valid(ai))
        return;
    uint8_t rm = 0;
    bool got = x0::prop<uint8_t>(ai, "RootMotionMode", rm);
    if (!T.rmFor.same(T.pawn))
    {
        T.rmFor = T.pawn;
        T.rm0.reset();
        if (got)
            T.rm0 = rm;
    }
    if (!got || rm != 1)
    {
        bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)1);
        T.rmN++;
        if (T.rmN <= 3 || T.rmN % 50 == 0)
            LOG("body.tgt_still ok=" + std::string(tf(ok)) + " act=ignore obj=" + lf_quote(x0::obj_name(T.pawn)) +
                " from=" + (got ? lg::inum(rm) : std::string("nil")) + " to=1 n=" + lg::inum(T.rmN));
    }
    Ref cm = pref(T.pawn, "CharacterMovement");
    Vec3 v;
    if (!valid(cm) || !x0::prop<Vec3>(cm, "Velocity", v) || v.x * v.x + v.y * v.y + v.z * v.z < 1)
        return;
    x0::call0(cm, L"StopMovementImmediately");
    T.stopN++;
    if (T.stopN <= 3 || T.stopN % 50 == 0)
        LOG(fmt("body.tgt_stop obj=%s speed_cms=%.0f n=%d", lf_quote(x0::obj_name(T.pawn)).c_str(),
                std::sqrt(v.x * v.x + v.y * v.y), T.stopN));
}

void tgt_walk(Body &T)
{
    Ref cm = pref(T.pawn, "CharacterMovement");
    uint8_t mm = 0;
    std::optional<int> cur;
    if (valid(cm) && x0::prop<uint8_t>(cm, "MovementMode", mm))
        cur = mm;
    auto nm = lg::tgt_mode(C, cur, T.walkFor.same(T.pawn));
    if (!nm)
        return;
    bool ok = Call(cm, L"SetMovementMode").i(L"NewMovementMode", *nm).i(L"NewCustomMode", 0).run();
    if (*nm == 1)
        T.walkFor = T.pawn;
    else
        T.walkFor.reset();
    T.walkN++;
    if (T.walkN <= 3 || T.walkN % 50 == 0)
        LOG(fmt("body.tgt_walk ok=%s obj=%s from=%d to=%d n=%d", tf(ok), lf_quote(x0::obj_name(T.pawn)).c_str(),
                (int)mm, *nm, T.walkN));
}

void tgt_cmc(Body &T)
{
    Ref cm = pref(T.pawn, "CharacterMovement");
    bool a = false;
    std::optional<bool> act;
    if (valid(cm) && x0::prop<bool>(cm, "bIsActive", a))
        act = a;
    auto on = lg::tgt_cmc(C, act, T.cmcOff.same(T.pawn));
    if (!on)
        return;
    bool ok = *on ? Call(cm, L"Activate").b(L"bReset", true).run() : x0::call0(cm, L"Deactivate");
    if (*on)
        T.cmcOff.reset();
    else
        T.cmcOff = T.pawn;
    T.cmcN++;
    if (T.cmcN <= 3 || T.cmcN % 50 == 0)
        LOG(fmt("body.tgt_cmc ok=%s act=%s obj=%s n=%d", tf(ok), *on ? "activate" : "deactivate",
                lf_quote(x0::obj_name(T.pawn)).c_str(), T.cmcN));
}

// Every modular SkeletalMeshComponent on the invisible target (head, torso armour, arms, legs) is
// inspected, but the main mesh is the one that owns the skeleton's kinematic PhysicsAsset bodies:
// modular parts are leader-posed by the body blueprint itself and can never create physics state.
// Kinematic bodies also need bUpdateJointsFromAnimation, otherwise they stay parked at the bind pose.
bool tgt_hb_seen(const Body &T, uint64_t a)
{
    return std::find(T.tgtHbFor.begin(), T.tgtHbFor.end(), a) != T.tgtHbFor.end();
}

void tgt_hb_mark(Body &T, uint64_t a)
{
    if (tgt_hb_seen(T, a))
        return;
    if (T.tgtHbFor.size() >= 64)
        T.tgtHbFor.clear();
    T.tgtHbFor.push_back(a);
}

// GetPhysicsAsset() is a plain C++ accessor rather than a reflected UFunction, so calling it through
// the reflection bridge always fails and reported "no physics asset" no matter what the mesh carried.
// The asset is the component's PhysicsAssetOverride, or the physics asset of the mesh asset it draws.
Ref tgt_phys_asset(const Ref &sm)
{
    if (!valid(sm))
        return Ref{};
    Ref pa;
    if (x0::prop<Ref>(sm, "PhysicsAssetOverride", pa) && valid(pa))
        return pa;
    Ref mesh;
    if (!x0::prop<Ref>(sm, "SkeletalMeshAsset", mesh) || !valid(mesh))
        if (!x0::prop<Ref>(sm, "SkinnedAsset", mesh) || !valid(mesh))
            return Ref{};
    if (x0::prop<Ref>(mesh, "PhysicsAsset", pa) && valid(pa))
        return pa;
    return Ref{};
}

int tgt_ce(const Ref &sm)
{
    Call c(sm, L"GetCollisionEnabled");
    return c.run() ? (int)c.ri() : -1;
}

bool tgt_actor_coll_on(const Ref &r)
{
    bool on = false;
    return bcall(r, L"GetActorEnableCollision", on) ? on : true;
}

// Clearing the owning actor's collision flag makes every component under it report NoCollision no
// matter what mode it carries, so a disabled actor silently removes the entire bone hitbox and every
// "fix" written through SetCollisionEnabled reads back as zero on the next sweep. The proxy therefore
// forces the actor flag on and turns off only the capsule.
bool tgt_actor_coll_force(const Ref &r)
{
    return valid(r) && !tgt_actor_coll_on(r) && set_collision(r, true);
}

// NoCollision disables every query and physics interaction of the component whatever its responses
// say, and it leaves the responses alone: they are rewritten wholesale by tgt_capsule_on, so zeroing
// them here would only add a call.
void tgt_capsule_off(const Ref &cap)
{
    Call(cap, L"SetCollisionEnabled").i(L"NewType", 0).run();
}

// The capsule carries the one table of responses in lg::tgt_capsule_response(): Pawn blocks (the
// remote player becomes solid for the local one), the interaction channel stays ignored so the
// invisible twin never answers [F] prompts, and Visibility/Camera/custom trace channels ignore so a
// bullet resolves on the mesh's bone bodies instead of the enclosing capsule.
void tgt_capsule_on(const Ref &cap)
{
    Call(cap, L"SetCollisionEnabled").i(L"NewType", 3).run();
    for (int ch = 0; ch < 32; ch++)
    {
        Call c(cap, L"SetCollisionResponseToChannel");
        c.i(L"Channel", ch).i(L"NewResponse", lg::tgt_capsule_response(ch));
        c.run();
    }
}

// True when the capsule already carries the wanted state. The hit-proxy sweep re-asserts the capsule
// every couple of seconds, and a full response rewrite there would be 33 reflected calls for nothing.
bool tgt_capsule_is(const Ref &cap, bool on)
{
    const int ce = tgt_ce(cap);
    if (!on)
        return ce == 0;
    if (ce != 3)
        return false;
    for (int ch : {2, 3, lg::tgt_interact_channel()})
    {
        Call c(cap, L"GetCollisionResponseToChannel");
        c.i(L"Channel", ch);
        if (!c.run() || (int)c.ri() != lg::tgt_capsule_response(ch))
            return false;
    }
    return true;
}

// Returns false only when the pawn has no capsule to drive. The first switch-on of a capsule always
// writes the full response table (like the mesh profile, once per component), so a proxy never keeps
// the spawn-time responses until some later overlap rewrites them.
bool tgt_capsule_set(Body &T, bool on)
{
    Ref cap = pref(T.pawn, "CapsuleComponent");
    if (!valid(cap))
        return false;
    if (!on)
    {
        if (!tgt_capsule_is(cap, false))
            tgt_capsule_off(cap);
        return true;
    }
    if (tgt_hb_seen(T, cap.address()) && tgt_capsule_is(cap, true))
        return true;
    tgt_capsule_on(cap);
    tgt_hb_mark(T, cap.address());
    return true;
}

// Applies lg::tgt_coll_policy() to the proxy. The actor flag stays on and the meshes are never touched
// here, so the bone hitboxes survive every state; only the capsule follows the overlap/cine state.
bool tgt_coll_apply(Body &T, bool overlap)
{
    const bool collide = FL("tgthb", 1) == 1;
    const lg::TgtCollPolicy p = lg::tgt_coll_policy(collide, overlap);
    if (collide)
        tgt_actor_coll_force(T.pawn);
    return tgt_capsule_set(T, p.capsule);
}

// A live human NPC body is the authority for how a mesh that bullets DO resolve per bone is set up:
// its profile name, its collision mode and its per-channel responses. Reading it costs a handful of
// reflected calls once per setup sweep, and it beats guessing Stalker 2 channel assignments.
HitProf tgt_hit_prof()
{
    HitProf p;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!valid(o) || is_body(o))
            continue;
        if (x0::full_name(o).find("BP_AI_Human_C") == std::string::npos)
            continue;
        Ref m = pref(o, "Mesh");
        if (!valid(m))
            continue;
        Call g(m, L"GetCollisionProfileName");
        if (g.run())
            p.name = g.rn();
        p.ce = tgt_ce(m);
        p.src = "npc";
        for (int ch = 0; ch < 32; ch++)
        {
            Call c(m, L"GetCollisionResponseToChannel");
            c.i(L"Channel", ch);
            if (!c.run())
                break;
            p.resp[ch] = (uint8_t)c.ri();
            p.respKnown = ch == 31;
        }
        break;
    }
    return p;
}

// Copies the reference setup onto one component: the named profile when one exists (its responses come
// with it), the reference's per-channel responses when it only had "Custom", or the built-in fallback
// table when there is no reference at all. Pawn is always forced to Ignore, so the invisible twin can
// never block the local player's capsule sweep - matching how a real body's mesh does not stop walkers.
// Returns the number of channel writes the engine accepted: a zero here means every
// SetCollisionResponseToChannel call was rejected, not that the profile path skipped them.
int tgt_hit_apply(const Ref &sm, const HitProf &p, bool perChan)
{
    int chans = 0;
    if (lg::tgt_prof_usable(p.name))
    {
        std::wstring w = W(p.name);
        Call(sm, L"SetCollisionProfileName").n(L"InCollisionProfileName", w.c_str()).run();
    }
    else if (perChan && p.respKnown)
    {
        for (int ch = 0; ch < 32; ch++)
        {
            const int r = ch == 2 ? 0 : (int)p.resp[ch];
            Call c(sm, L"SetCollisionResponseToChannel");
            c.i(L"Channel", ch).i(L"NewResponse", r);
            if (c.run())
                ++chans;
        }
    }
    else if (perChan)
    {
        for (int ch = 0; ch < 32; ch++)
        {
            Call c(sm, L"SetCollisionResponseToChannel");
            c.i(L"Channel", ch).i(L"NewResponse", lg::tgt_channel_response(ch));
            if (c.run())
                ++chans;
        }
    }
    // A named profile may block Pawn; the hit proxy must stay walk-through.
    Call pw(sm, L"SetCollisionResponseToChannel");
    pw.i(L"Channel", 2).i(L"NewResponse", 0);
    if (pw.run() && lg::tgt_prof_usable(p.name))
        ++chans;
    // ...and it may block the interaction trace, which would let the invisible twin answer [F]
    // prompts for whatever the player is actually aiming at.
    Call ia(sm, L"SetCollisionResponseToChannel");
    ia.i(L"Channel", lg::tgt_interact_channel()).i(L"NewResponse", 0);
    if (ia.run())
        ++chans;
    return chans;
}

HitCfg tgt_hitbox_setup(Body &T)
{
    HitCfg o;
    Ref mesh = pref(T.pawn, "Mesh");
    std::vector<Ref> sms = comps(T.pawn, L"/Script/Engine.SkeletalMeshComponent");
    if (valid(mesh) && std::none_of(sms.begin(), sms.end(), [&](const Ref &c) { return c.same(mesh); }))
        sms.push_back(mesh);
    if (valid(mesh))
    {
        Call g(mesh, L"GetCollisionProfileName");
        if (g.run())
            o.profOwn = g.rn();
        o.ce0 = tgt_ce(mesh);
        o.meshPa = valid(tgt_phys_asset(mesh)) ? 1 : 0;
    }
    const bool collide = FL("tgthb", 1) == 1;
    const bool perChan = FL("tgtchan", 1) == 1;
    const lg::TgtCollPolicy policy = lg::tgt_coll_policy(collide, T.tgtNoColl);
    const bool actorCe0 = tgt_actor_coll_on(T.pawn);
    const bool actorFixed = collide && tgt_actor_coll_force(T.pawn);
    bool capOk = false;
    HitProf prof;
    bool haveProf = false;
    for (const Ref &sm : sms)
    {
        if (!valid(sm))
            continue;
        o.parts++;
        if (x0::prop_set<bool>(sm, "bPauseAnims", false))
            o.paOff++;
        if (Call(sm, L"SetComponentTickEnabled").b(L"bEnabled", true).run())
            o.tick++;
        x0::prop_set<bool>(sm, "bEnableUpdateRateOptimizations", false);
        x0::prop_set<bool>(sm, "bNoSkeletonUpdate", false);
        if (x0::prop_set<uint8_t>(sm, "VisibilityBasedAnimTickOption", (uint8_t)0))
            o.visOk++;
        if (!collide)
            continue;
        if (valid(tgt_phys_asset(sm)))
            o.paN++;
        if (x0::prop_set<bool>(sm, "bUpdateJointsFromAnimation", true))
            o.joints++;
        if (x0::prop_set<bool>(sm, "bAlwaysCreatePhysicsState", true))
            o.phys++;
        if (!haveProf)
        {
            prof = tgt_hit_prof();
            // The reference mesh usually reports "Custom", which carries no channel responses at all,
            // so the configured fallback has to be resolved *before* the parts are touched:
            // tgt_hit_apply() writes whatever name it is handed onto every mesh component.
            prof.name = lg::tgt_prof_choice(prof.name, FS("tgthbprof"));
            haveProf = true;
        }
        // Setting a profile recreates the physics state, so the reference setup is applied exactly
        // once per component: re-applying it on every sweep would keep dropping the bodies.
        if (!tgt_hb_seen(T, sm.address()))
        {
            if (lg::tgt_prof_usable(prof.name))
                o.prof++;
            o.chans += tgt_hit_apply(sm, prof, perChan);
            tgt_hb_mark(T, sm.address());
        }
        // The actor flag gates the component read-back, so it has to be on before the mode is written
        // and re-read: a disabled actor reports NoCollision for every part no matter what was set.
        tgt_actor_coll_force(T.pawn);
        if (lg::tgt_ce_needs_fix(tgt_ce(sm), tgt_actor_coll_on(T.pawn)) &&
            Call(sm, L"SetCollisionEnabled").i(L"NewType", 3).run())
            o.coll++;
    }
    // The capsule is driven here only after the first sweep: on a fresh spawn the overlap check in
    // tgt_tick decides its first state, so it is never switched on for a tick while the local player
    // stands inside the proxy. Unconditional on `collide`, so a live tgthb 1->0 flip parks it too.
    if (T.tgtHitParts > 0)
        capOk = tgt_capsule_set(T, policy.capsule);
    o.profName = lg::tgt_prof_choice(prof.name, FS("tgthbprof"));
    o.profSrc = prof.src;
    o.ce1 = tgt_ce(mesh);
    if (collide && o.parts > 0 && (T.tgtHitParts == 0 || o.ce0 != o.ce1 || o.ce1 != 3))
        LOG(fmt("body.target_hitbox_coll ref_ce=%d actor_ce=%d/%d actor_fix=%d cap_ok=%d mesh_ce=%d/%d prof_ce=%d "
                "policy=%d/%d/%d",
                prof.ce, actorCe0 ? 1 : 0, tgt_actor_coll_on(T.pawn) ? 1 : 0, actorFixed ? 1 : 0, capOk ? 1 : 0, o.ce0,
                o.ce1, prof.ce, policy.actor ? 1 : 0, policy.capsule ? 1 : 0, policy.mesh));
    return o;
}

// Leader pose drives the proxy's bones from the puppet, but the engine refuses to create physics state
// on a leader-posed skeletal mesh (USkeletalMeshComponent::ShouldCreatePhysicsState), so the proxy
// loses every PhysicsAsset body a bullet trace can hit. This path is kept only for an explicit A/B run.
void tgt_pose_leader(Body &T, const Ref &tm, const Ref &pm, double now)
{
    if (T.tgtPoseFor.same(pm) && T.tgtPoseMesh.same(tm))
        return;
    Ref aa = ocall(tm, L"GetSkeletalMeshAsset");
    Ref ab = ocall(pm, L"GetSkeletalMeshAsset");
    Ref skA, skB;
    bool skSame = false;
    if (valid(aa) && valid(ab))
        skSame = aa.same(ab) || (x0::prop<Ref>(aa, "Skeleton", skA) && x0::prop<Ref>(ab, "Skeleton", skB) &&
                                 valid(skA) && skA.same(skB));
    if (!skSame)
    {
        if (T.tgtPoseN <= 3)
        {
            T.tgtPoseN++;
            LOG("body.target_pose on=0 why=skeleton_mismatch");
        }
        return;
    }
    const bool ok = Call(tm, L"SetLeaderPoseComponent")
                        .o(L"NewLeaderBoneComponent", pm)
                        .b(L"bForceUpdate", true)
                        .b(L"bInFollowerShouldTickPose", false)
                        .run();
    if (ok)
    {
        T.tgtPoseFor = pm;
        T.tgtPoseMesh = tm;
    }
    else
        T.tgtPoseAt = now + 30; // do not hammer a rejected leader
    const bool prevOk = T.tgtPoseOk;
    T.tgtPoseOk = ok;
    if (T.tgtPoseN <= 3 || ok != prevOk)
    {
        T.tgtPoseN++;
        LOG(fmt("body.target_pose on=1 ok=%s mode=leader leader=%s same_asset=%d", tf(ok),
                lf_quote(x0::obj_name(pm)).c_str(), aa.same(ab) ? 1 : 0));
    }
}

// The visible puppet runs the real animation state machine (crouch/aim/run clips); the invisible
// target does not. Since the proxy cannot be a leader-posed follower (that costs it every hit body),
// it keeps its own AnimInstance and replays the same montage the puppet plays: both components pose
// the same skeleton from the same asset, so head, hips, arms and legs land where the shooter sees them,
// while the proxy still owns kinematic PhysicsAsset bodies.
void tgt_pose_sync(Body &T, Body &P, double now, bool moving)
{
    const lg::TgtPoseMode mode = lg::tgt_pose_mode((int)FL("tgtpose", 1));
    Ref tm = pref(T.pawn, "Mesh");
    if (!valid(tm))
        return;
    if (mode == lg::TgtPoseMode::off)
    {
        tgt_pose_clear(T, "off");
        return;
    }
    const bool havePup = body_ok(P) && !V().far.on;
    Ref pm = havePup ? pref(P.pawn, "Mesh") : Ref{};
    if (!valid(pm) || pm.same(tm))
    {
        tgt_pose_clear(T, valid(pm) ? "same_mesh" : "no_puppet");
        return;
    }
    if (mode == lg::TgtPoseMode::leader)
    {
        if (valid(T.tgtMon) || !T.tgtOv.empty())
            tgt_pose_clear(T, "leader_mode");
        tgt_pose_leader(T, tm, pm, now);
        return;
    }
    Ref tai = pm_ai(T);
    if (!valid(tai))
    {
        T.tgtPoseOk = false;
        T.tgtPoseN++;
        if (T.tgtPoseN <= 3)
            LOG("body.target_pose on=0 why=no_anim_instance");
        return;
    }
    const lg::TgtPoseSrc src = lg::tgt_pose_src(P.sleepAnim, valid(P.sleepMon), valid(P.pm.mon), P.pm.rate);
    const Ref mon = src.sleep ? P.sleepMon : P.pm.mon;
    const bool haveCur = valid(T.tgtMon) && T.tgtMonAI == tai.address();
    const bool curIsWant = haveCur && valid(mon) && T.tgtMon.same(mon);
    // The proxy's own AnimInstance can end a mirrored clip on its own (hit-react, staged transition)
    // while the puppet keeps playing it. It is asked once per resync window, on the frame that would
    // otherwise keep the clip, and a false answer replays it, so an interrupt can never leave the hit
    // bodies frozen in pose; asking every tick would spend a reflected call on a state that changes
    // at most once per clip.
    bool playing = true;
    if (curIsWant && now >= T.tgtPosePosAt)
    {
        Call ip(tai, L"Montage_IsPlaying");
        ip.o(L"Montage", T.tgtMon);
        playing = ip.run() && ip.rb();
    }
    const lg::TgtPoseAct act = lg::tgt_pose_act(haveCur, curIsWant, valid(mon), playing);
    if (act == lg::TgtPoseAct::stop)
    {
        Call(tai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", T.tgtMon).run();
        T.tgtMon.reset();
        T.tgtMonAI = 0;
        T.tgtPoseOk = false;
        LOG("body.target_pose on=0 why=clip_done");
        return;
    }
    if (act == lg::TgtPoseAct::play)
    {
        if (haveCur)
            Call(tai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", T.tgtMon).run();
        const float rate = (float)src.rate;
        Call mp(tai, L"Montage_Play");
        mp.o(L"MontageToPlay", mon)
            .f(L"InPlayRate", rate)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", src.sleep);
        const bool ok = mp.run() && mp.rf() > 0.0f;
        T.tgtMon = ok ? mon : Ref{};
        T.tgtMonAI = ok ? tai.address() : 0;
        T.tgtPoseOk = ok;
        T.tgtPosePosAt = 0;
        T.tgtPoseN++;
        if (ok && src.section)
        {
            // The puppet is put to sleep by jumping the montage to its idle section; the mirror has
            // to land in the same section or the position resync below fights the clip.
            const std::wstring sec = W(src.section);
            Call(tai, L"Montage_JumpToSection").n(L"SectionName", sec.c_str()).o(L"Montage", mon).run();
        }
        if (T.tgtPoseN <= 5 || T.tgtPoseN % 100 == 0)
            LOG(fmt("body.target_pose on=1 ok=%s mode=mirror clip=%s rate=%.2f ai=%s n=%d", tf(ok),
                    lf_quote(src.sleep ? std::string("sleep") : lg::leaf_of(P.pm.clip.value_or(std::string()), '/'))
                        .c_str(),
                    rate, lf_quote(x0::obj_name(tai)).c_str(), T.tgtPoseN));
        if (!ok)
            return;
    }
    else
        // `pose` means "our clip drives the proxy right now": the crouch mesh lift is only correct
        // when a mirrored crouch clip is actually folding the skeleton.
        T.tgtPoseOk = valid(T.tgtMon);
    // The puppet's weapon stance, detector pose and upper-body action clips live on their own overlay
    // slots, not on the base locomotion montage. Leaving them out folds the proxy's arms into a bare
    // pose while the visual puppet holds a rifle, which is exactly the 17-20 cm forearm gap a shot
    // aimed at the visual arm falls through. Replay each active slot montage on the proxy's own
    // AnimInstance; `bStopAllMontages=false` keeps the base and overlay slots blended like the puppet.
    // The only AnimInstance property the puppet animation code writes is RootMotionMode (the mesh-level
    // URO flags are not pose state), and tgt_still() already forces the proxy to NoRootMotion.
    std::vector<lg::OvWant> want;
    want.reserve(P.pm.ov.size());
    for (const auto &kv : P.pm.ov)
        want.push_back({kv.first, kv.second.key});
    std::map<std::string, lg::OvCur> cur;
    for (const auto &kv : T.tgtOv)
        cur[kv.first] = {kv.second.key, kv.second.ai == tai.address() && valid(kv.second.mon), kv.second.bad};
    for (const lg::OvStep &st : lg::tgt_ov_plan(want, cur))
    {
        auto cit = T.tgtOv.find(st.slot);
        if (st.act == lg::OvAct::stop)
        {
            if (cit != T.tgtOv.end())
            {
                if (valid(cit->second.mon))
                    Call(tai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", cit->second.mon).run();
                T.tgtOv.erase(cit);
            }
            continue;
        }
        if (st.act == lg::OvAct::keep)
            continue;
        auto pit = P.pm.ov.find(st.slot);
        if (pit == P.pm.ov.end() || !valid(pit->second.mon) || !x0::is_a(pit->second.mon, L"AnimMontage"))
            continue; // the slot clip is still being created; the next pose sync retries
        const int badPrev = cit != T.tgtOv.end() ? cit->second.bad : 0;
        if (cit != T.tgtOv.end())
        {
            if (valid(cit->second.mon))
                Call(tai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", cit->second.mon).run();
            T.tgtOv.erase(cit);
        }
        Call ovp(tai, L"Montage_Play");
        ovp.o(L"MontageToPlay", pit->second.mon)
            .f(L"InPlayRate", 1.0f)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", false);
        const bool ovOk = ovp.run() && ovp.rf() > 0.0f;
        T.tgtOv[st.slot] = Body::TgtOv{st.key, ovOk ? pit->second.mon : Ref{}, tai.address(), ovOk ? 0 : badPrev + 1};
        if (T.tgtPoseN <= 5)
        {
            const std::string rel = pit->second.key.substr(0, pit->second.key.find('|'));
            LOG(fmt("body.target_pose_ov ok=%d act=play slot=%s clip=%s", ovOk ? 1 : 0, st.slot.c_str(),
                    lf_quote(lg::leaf_of(rel, '/')).c_str()));
        }
    }
    // A long clip drifts when one instance drops frames; resync from the puppet's own position so the
    // hit bodies stay on the pose the shooter sees instead of sliding behind it. An action frame or a
    // moving pawn needs the tight window; an idle body without overlays keeps the slow correction.
    const bool action = P.acSt.has_value() || P.ovAcSt.has_value() || !P.pm.ov.empty() || !T.tgtOv.empty();
    const double gap = lg::tgt_resync_gap(moving, action);
    if ((valid(T.tgtMon) || !T.tgtOv.empty()) && now >= T.tgtPosePosAt)
    {
        T.tgtPosePosAt = now + gap;
        Ref pai = ocall(pm, L"GetAnimInstance");
        if (valid(T.tgtMon))
        {
            Call(tai, L"Montage_SetPlayRate").o(L"Montage", T.tgtMon).f(L"NewPlayRate", (float)src.rate).run();
            if (valid(pai))
            {
                Call gp(pai, L"Montage_GetPosition");
                gp.o(L"Montage", T.tgtMon);
                if (gp.run())
                    Call(tai, L"Montage_SetPosition").o(L"Montage", T.tgtMon).f(L"NewPosition", gp.rf()).run();
            }
        }
        for (auto &kv : T.tgtOv)
        {
            if (!valid(kv.second.mon))
                continue;
            Call(tai, L"Montage_SetPlayRate").o(L"Montage", kv.second.mon).f(L"NewPlayRate", 1.0f).run();
            auto pit = P.pm.ov.find(kv.first);
            if (!(valid(pai) && pit != P.pm.ov.end() && valid(pit->second.mon)))
                continue;
            Call gpv(pai, L"Montage_GetPosition");
            gpv.o(L"Montage", pit->second.mon);
            if (gpv.run())
                Call(tai, L"Montage_SetPosition").o(L"Montage", kv.second.mon).f(L"NewPosition", gpv.rf()).run();
        }
    }
}

// ACharacter::Crouch() cannot move a pawn whose CharacterMovement is deactivated, so the crouch is
// written straight onto the capsule/mesh: half-height shrinks by `drop`, the mesh lifts by the same
// amount (feet stay planted) and bIsCrouched is published for the anim BP. No CMC re-activation, so
// no locomotion drift comes back.
void tgt_crouch(Body &T, bool want, double now)
{
    Ref cap = pref(T.pawn, "CapsuleComponent");
    Ref mesh = pref(T.pawn, "Mesh");
    float hh = 0;
    const bool gotHh = valid(cap) && fcall(cap, L"GetScaledCapsuleHalfHeight", hh);
    if (!T.tgtCapFor.same(cap) || !(T.tgtHh0 > 1))
    {
        T.tgtCapFor = cap;
        T.tgtHh0 = gotHh && hh > 10 ? (double)hh : 88.0;
        T.tgtCrouch.reset();
        T.tgtCrAt = 0;
    }
    const bool cur = T.tgtCrouch.value_or(false);
    if (gotHh && !cur && (double)hh > T.tgtHh0 + 0.5)
        T.tgtHh0 = hh;
    if (FL("tgtcrouch", 1) != 1)
        return;
    if (valid(mesh) && !T.tgtMeshFor.same(mesh))
    {
        Vec3 b;
        T.tgtMeshFor = mesh;
        T.tgtMeshZ = x0::prop<Vec3>(mesh, "RelativeLocation", b) ? b.z : 0;
    }
    const double drop = FL("tgtcrdrop", 40);
    lg::CrouchPose cp = lg::tgt_crouch_pose(T.tgtHh0, drop, want);
    // The mesh lift is UE's ACharacter crouch compensation (actor drops by the shrink, mesh rises by it,
    // so the feet stay planted). It is only correct when the skeleton actually folds into a crouch --
    // i.e. when the pose leader drives the crouch clip; otherwise the hit proxy would float.
    const double meshDz = T.tgtPoseOk ? cp.mesh_dz : 0.0;
    if (cur == want && std::fabs(T.tgtCrDz - meshDz) < 0.01 && now - T.tgtCrAt < 2.0)
        return;
    bool ok = true;
    if (valid(cap))
        ok = Call(cap, L"SetCapsuleHalfHeight").f(L"HalfHeight", (float)cp.hh).b(L"bUpdateOverlaps", false).run();
    Vec3 ml;
    if (valid(mesh) && x0::prop<Vec3>(mesh, "RelativeLocation", ml))
    {
        const double wantZ = T.tgtMeshZ + meshDz;
        if (std::fabs(ml.z - wantZ) > 0.05)
            Call(mesh, L"K2_SetRelativeLocation")
                .v(L"NewLocation", Vec3{ml.x, ml.y, wantZ})
                .b(L"bSweep", false)
                .b(L"bTeleport", true)
                .run();
    }
    x0::prop_set<bool>(T.pawn, "bIsCrouched", want);
    T.tgtCrouch = want;
    T.tgtCrAt = now;
    T.tgtCrDz = meshDz;
    T.tgtCrouchN++;
    if (T.tgtCrouchN <= 8 || T.tgtCrouchN % 50 == 0)
    {
        bool isCr = false;
        x0::prop<bool>(T.pawn, "bIsCrouched", isCr);
        float nowHh = 0;
        fcall(cap, L"GetScaledCapsuleHalfHeight", nowHh);
        LOG(fmt("body.target_crouch ok=%s want=%d cur=%d hh_cm=%.1f n=%d mode=capsule base_cm=%.1f drop_cm=%.0f "
                "mesh_dz_cm=%.1f pose=%d",
                tf(ok), want ? 1 : 0, isCr ? 1 : 0, nowHh, T.tgtCrouchN, T.tgtHh0, drop, meshDz, T.tgtPoseOk ? 1 : 0));
    }
}

// Bone-level proof that the proxy's skeleton tracks the pose the shooter sees: every bone the proxy and the
// puppet share is sampled on both meshes and the distance recorded. The summary gives the spread across the
// whole skeleton (p95, worst, top offenders), the root offset, and the overlay clips the proxy is driven by,
// so a friendly-fire miss shows which bones lagged and under which animation.
void tgt_bones(Body &T, Body &P, double now)
{
    if (FL("tgtbones", 1) != 1 || now < T.tgtBoneAt)
        return;
    T.tgtBoneAt = now + 10;
    if (!body_ok(P) || V().far.on)
        return;
    Ref tm = pref(T.pawn, "Mesh"), pm = pref(P.pawn, "Mesh");
    if (!(valid(tm) && valid(pm)))
        return;
    const uint64_t ep = x0::local_world_epoch();
    if ((uintptr_t)tm.address() != T.tgtBoneTm || (uintptr_t)pm.address() != T.tgtBonePm || ep != T.tgtBoneEp)
    {
        T.tgtBoneNames.clear();
        Call cn(tm, L"GetNumBones");
        const int nb = cn.run() ? std::min((int)cn.ri(), 1024) : 0;
        for (int i = 0; i < nb; i++)
        {
            Call c(tm, L"GetBoneName");
            c.i(L"BoneIndex", i);
            if (c.run())
            {
                std::string nm = c.rn();
                if (!nm.empty() && nm != "None")
                    T.tgtBoneNames.push_back(std::move(nm));
            }
        }
        T.tgtBoneTm = (uintptr_t)tm.address();
        T.tgtBonePm = (uintptr_t)pm.address();
        T.tgtBoneEp = ep;
    }
    std::vector<lg::BoneDelta> deltas;
    deltas.reserve(T.tgtBoneNames.size());
    for (const std::string &b : T.tgtBoneNames)
    {
        Vec3 a, q;
        if (rd_sock(tm, b.c_str(), a) && rd_sock(pm, b.c_str(), q))
            deltas.push_back({b, rd_dist(a, q)});
    }
    Vec3 ta, pa;
    const double dRoot = (loc(T.pawn, ta) && loc(P.pawn, pa)) ? rd_dist(ta, pa) : -1.0;
    std::string ov;
    for (const auto &kv : P.pm.ov)
    {
        if (!ov.empty())
            ov += ',';
        ov += kv.first + ':' + lg::leaf_of(kv.second.key, '/');
    }
    if (ov.empty())
        ov = "-";
    const lg::BoneDiffSummary sum = lg::summarize_bone_deltas(std::move(deltas), 3);
    LOG(fmt("body.target_bones n=%d d_root_cm=%.1f p95_cm=%.1f max_cm=%.1f top=%s pose=%d clip=%s ov=%s", sum.n, dRoot,
            sum.p95Cm, sum.maxCm, lf_quote(sum.top).c_str(), T.tgtPoseOk ? 1 : 0,
            lf_quote(lg::leaf_of(P.pm.clip.value_or(std::string()), '/')).c_str(), lf_quote(ov).c_str()));
}

void tgt_tick()
{
    Pl &s = V();
    Body &T = s.tgt;
    Body &P = s.pup;
    lg::RSnap r;
    bool hr = remote_snap(r);
    Vec3 lp;
    bool hl = local_pos(lp);
    if (hr && FL("kzsafe", 0) == 1 && !remote_in(r, "target"))
    {
        tg_park("kz");
        return;
    }
    if (!(hr && hl))
        return;
    double now = x0::now();
    const bool moving = std::hypot(r.vx, r.vy) >= 10.0;
    if (s.far.on && !x0::is_host())
    {
        tg_park("far");
        return;
    }
    if (any_cine())
    {
        tg_park("cine");
        if (body_ok(T) && !T.tgtNoColl)
        {
            // Park only the capsule: clearing the actor flag would make every mesh read NoCollision and
            // strip the hitbox for as long as the cinematic (including a remote NPC dialogue) lasts.
            tgt_coll_apply(T, true);
            T.tgtNoColl = true;
            LOG("body.target_coll on=1 cap=0 why=cine");
        }
        return;
    }
    tg_back();
    if (!body_ok(T))
    {
        if (has(T.pawn))
        {
            std::string how = "gone";
            bool ok = true;
            if (T.uid && *T.uid > 0 && valid(local_pawn()))
            {
                how = "destroy_model_offline";
                ok = destroy_model(*T.uid);
            }
            LOG(fmt("body.target_drop why=invalid_pawn ok=%d how=%s", ok ? 1 : 0, how.c_str()));
            tg_note("invalid", -1);
            pup_flash_reset(T);
            tgt_pose_clear(T, "pawn_drop");
            T.pawn.reset();
            T.path.reset();
            T.uid.reset();
            T.setup = false;
            T.tgtNoColl = false;
            T.tgtMoved = false;
            T.tgtSpineLogged = false;
            T.tgtBoneAt = 0;
            T.retryAt = now + 2;
            publish_keep_uids();
            if (!valid(local_pawn()))
                body_lost();
        }
        if (P.spawnAt || (!body_ok(P) && !(s.far.on && x0::is_host())))
            return;
        T.force = s.far.on && x0::is_host();
        if (FL("avatar", 1) == 1 && now - r.recv < 5)
            pup_spawn(T, r, lp, now, "Nola_RemoteTarget", 4000, 6000, "target");
        return;
    }
    const bool fresh = !T.setup;
    bool okH = false, tickOn = false;
    int ovOff = 0, visOk = 0, paOff = 0, smTick = 0, meshColl = -1;
    HitCfg hb;
    if (fresh)
    {
        T.setup = true;
        T.tgtNoColl = false;
        T.tgtMoved = false;
        T.tgtSpineLogged = false;
        T.god = false;
        T.godAt = 0;
        T.deadAt.reset();
        pup_flash_reset(T);
        tg_note("ready", -1);
        okH = hide_actor(T.pawn, true);
        tickOn = Call(T.pawn, L"SetActorTickEnabled").b(L"bEnabled", true).run();
        for (const Ref &pc : comps(T.pawn, L"/Script/Engine.PrimitiveComponent"))
        {
            if (valid(pc) && Call(pc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run())
                ovOff++;
        }
        // Hidden actor skips RefreshBoneTransforms: keep bone hitboxes (PhysicsAsset) following the pawn.
        hb = tgt_hitbox_setup(T);
        visOk = hb.visOk;
        paOff = hb.paOff;
        smTick = hb.tick;
        T.tgtHitParts = hb.parts;
        T.tgtHitAt = now;
        tgt_pose_sync(T, P, now, moving);
        {
            Ref mesh = pref(T.pawn, "Mesh");
            // Actor collision has to be restored before the read-back: while the actor flag is off the
            // engine reports NoCollision for the mesh regardless of the mode it actually carries.
            if (FL("tgthb", 1) == 1)
                tgt_actor_coll_force(T.pawn);
            meshColl = tgt_ce(mesh);
            // A pose change must never leave the proxy without physics state: re-force the mode and
            // report what it settled on, which is the number that explains missing limb hitboxes.
            if (meshColl != -1 && !lg::tgt_ce_ok(meshColl) && Call(mesh, L"SetCollisionEnabled").i(L"NewType", 3).run())
                meshColl = tgt_ce(mesh);
        }
        T.tgtBoneAt = 0;
        tgt_bones(T, P, now);
        const lg::TgtPoseMode pmode = lg::tgt_pose_mode((int)FL("tgtpose", 1));
        LOG(fmt(
            "body.target_hitbox parts=%d pa=%d mesh_pa=%d coll=%d joints=%d phys=%d prof=%s prof_own=%s prof_src=%s "
            "prof_n=%d chans=%d pose=%d mode=%s ce=%d/%d/%d actor_ce=%d cap_ce=%d",
            hb.parts, hb.paN, hb.meshPa, hb.coll, hb.joints, hb.phys, hb.profName.c_str(), hb.profOwn.c_str(),
            hb.profSrc.c_str(), hb.prof, hb.chans, T.tgtPoseOk ? 1 : 0,
            pmode == lg::TgtPoseMode::mirror   ? "mirror"
            : pmode == lg::TgtPoseMode::leader ? "leader"
                                               : "off",
            hb.ce0, hb.ce1, meshColl, tgt_actor_coll_on(T.pawn) ? 1 : 0,
            valid(pref(T.pawn, "CapsuleComponent")) ? tgt_ce(pref(T.pawn, "CapsuleComponent")) : -1));
    }
    else if (now - T.tgtHitAt >= 2.0)
    {
        // Modular parts keep arriving after the spawn (armour/head slots), so re-scan and re-enable.
        T.tgtHitAt = now;
        // The hit proxy must never become visible (a posed mesh would render a second body).
        bool hig = false;
        if (x0::prop<bool>(T.pawn, "bHidden", hig) && !hig && hide_actor(T.pawn, true))
            LOG("body.target_hide again=1 why=unhidden");
        HitCfg rc = tgt_hitbox_setup(T);
        if (rc.parts != T.tgtHitParts || lg::tgt_ce_ok(rc.ce1) != lg::tgt_ce_ok(rc.ce0))
        {
            LOG(fmt("body.target_hitbox parts=%d new=%d pa=%d mesh_pa=%d coll=%d ce=%d/%d pose=%d", rc.parts,
                    rc.parts - T.tgtHitParts, rc.paN, rc.meshPa, rc.coll, rc.ce0, rc.ce1, T.tgtPoseOk ? 1 : 0));
            T.tgtHitParts = rc.parts;
        }
    }
    {
        // Mirroring runs faster than the leader path: a stale clip puts the proxy's bodies behind the
        // pose the shooter aims at.
        const double poseSecs = lg::tgt_pose_mode((int)FL("tgtpose", 1)) == lg::TgtPoseMode::leader ? 0.5 : 0.1;
        if (!fresh && now - T.tgtPoseAt >= poseSecs)
        {
            T.tgtPoseAt = now;
            tgt_pose_sync(T, P, now, moving);
        }
    }
    tgt_bones(T, P, now);
    // Prevent night AI from turning on a phantom floating headlamp on the invisible remote target pawn
    if (!T.flFor.same(T.pawn))
    {
        pup_flash_reset(T);
        T.flFor = T.pawn;
    }
    {
        bool justLocked = false;
        if (!T.flLocked)
        {
            if (lock_npc_flashlight(T.pawn.address()))
            {
                T.flLocked = true;
                justLocked = true;
            }
            else
            {
                S().hl.lockFail++;
            }
        }
        Ref tfc = pref(T.pawn, "FlashlightComponent");
        if (valid(tfc) && (justLocked || !tfc.same(T.flComp)))
        {
            T.flComp = tfc;
            x0::call0(T.pawn, L"ForceTurnOffFlashlight");
        }
    }
    if (FL("tgtgod", 0) == 1 && now >= T.godAt)
    {
        T.godAt = now + 5;
        bool ok = false;
        if (!T.uid)
        {
            T.uid = guid_of(T.pawn);
            if (T.uid)
                publish_keep_uids();
        }
        if (T.uid)
        {
            Ref b = x0::first_of(L"CustomConsoleManagerBuild");
            ok = valid(b) &&
                 Call(b, L"XSetEntityUnkillableByUID").i(L"EntityUID", *T.uid).b(L"bGodModeState", true).run();
        }
        if (!T.god || !ok)
            LOG("body.target_unkillable ok=" + std::string(tf(ok)) + " uid=" + ostr(T.uid) +
                (ok ? "" : " why=call_failed"));
        T.god = ok;
    }
    tgt_still(T);
    tgt_walk(T);
    tgt_cmc(T);
    {
        lg::Mv mv = lg::mv_parse(rpart("MV").value_or(""));
        tgt_crouch(T, mv.c && *mv.c == "1", now);
    }
    lg::PupPos pos = (s.far.on || !body_ok(P)) ? lg::PupPos{} : P.pos;
    if (!pos.has)
    {
        pos.x = r.x;
        pos.y = r.y;
        pos.z = r.z;
    }
    {
        const double dxy = std::hypot(lp.x - pos.x, lp.y - pos.y);
        const double dz = std::fabs(lp.z - pos.z);
        const bool wantNoColl = T.tgtNoColl ? (dxy < 95.0 && dz < 200.0) : (dxy < 75.0 && dz < 180.0);
        if (wantNoColl != T.tgtNoColl || fresh)
        {
            // Actor collision gates every component's reported mode, so the overlap rule that keeps the
            // invisible twin from shoving the local player turns off the capsule only (disabling the
            // actor here made point-blank FF shots miss the entire bone hitbox). Once the player stands
            // clear (95 cm) the capsule is turned back on, so the remote player is solid again.
            const bool actorWas = tgt_actor_coll_on(T.pawn);
            Ref cap = pref(T.pawn, "CapsuleComponent");
            const int capCeWas = valid(cap) ? tgt_ce(cap) : -1;
            tgt_coll_apply(T, wantNoColl);
            T.tgtNoColl = wantNoColl;
            // Report only when the proxy's collision actually moved.
            const int capCeNow = valid(cap) ? tgt_ce(cap) : -1;
            if (fresh || actorWas != tgt_actor_coll_on(T.pawn) || capCeWas != capCeNow)
                LOG(fmt("body.target_coll on=1 cap=%d why=%s", capCeNow, wantNoColl ? "overlap" : "clear"));
        }
        if (fresh)
            LOG(fmt("body.target_hide ok=%s overlap_off=%d vis_ok=%d pa_off=%d sm_tick=%d actor_tick=%d mesh_coll=%d "
                    "coll=%d",
                    tf(okH), ovOff, visOk, paOff, smTick, tickOn ? 1 : 0, meshColl, wantNoColl ? 0 : 1));
        if (!fresh && T.tgtMoved && !T.tgtSpineLogged)
        {
            Ref mesh = pref(T.pawn, "Mesh");
            Vec3 aloc{}, sloc{};
            if (valid(mesh) && loc(T.pawn, aloc) && rd_sock(mesh, "jnt_spine_01", sloc))
            {
                T.tgtSpineLogged = true;
                LOG(fmt("body.target_spine d_cm=%.1f dz_cm=%.1f actor_z=%.0f spine_z=%.0f", rd_dist(aloc, sloc),
                        sloc.z - aloc.z, aloc.z, sloc.z));
            }
        }
    }
}

void tgt_fast()
{
    St &g = S();
    Pl &s = V();
    Body &T = s.tgt;
    Body &P = s.pup;
    if ((s.far.on && !x0::is_host()) || any_cine() || !body_ok(T) || !T.setup || T.parkOn)
        return;
    lg::RSnap r;
    if (!remote_snap(r))
        return;
    if (FL("kzsafe", 0) == 1 && !remote_in(r, "target"))
        return;
    double now = x0::now();
    lg::PupPos pos = (s.far.on || !body_ok(P)) ? lg::PupPos{} : P.pos;
    // The puppet's smoothed position lags its own live actor during a run; the hit proxy has to sit on
    // the actor the shooter sees, not on the receiver-side interpolation one frame behind it.
    Vec3 live{};
    if (!s.far.on && body_ok(P) && loc(P.pawn, live) && std::isfinite(live.x) && std::isfinite(live.y) &&
        std::isfinite(live.z))
        pos = lg::PupPos{true, live.x, live.y, live.z};
    if (!pos.has)
    {
        pos.x = r.x;
        pos.y = r.y;
        pos.z = r.z;
    }
    if (!set_loc(T.pawn, Vec3{pos.x, pos.y, pos.z}))
        return;
    T.tgtMoved = true;
    std::optional<double> yw = P.yaw;
    Rot liveRot;
    if (!s.far.on && body_ok(P) && rot(P.pawn, liveRot) && std::isfinite(liveRot.yaw))
        yw = liveRot.yaw;
    if (!yw)
        yw = r.yaw;
    if (yw)
        set_yaw(T.pawn, *yw);
    float hpf = 0;
    if (!fcall(T.pawn, L"GetHP", hpf))
        return;
    double hp = hpf;
    bool alive = true;
    if (!bcall(T.pawn, L"IsAlive", alive))
        return;
    bool dead = !alive;
    if (dead && T.god && FL("tgtgod", 0) == 1)
    {
        bool first = !T.deadAt;
        if (first)
            T.deadAt = now;
        if (now - *T.deadAt < FL("tgtgodwait", 2))
        {
            dead = false;
            if (first)
            {
                T.held++;
                if (T.held <= 5 || T.held % 50 == 0)
                    LOG(fmt("body.target_lethal_held hp=%.1f ref=%s n=%d", hp, ostrd(T.ref).c_str(), T.held));
            }
        }
    }
    else
        T.deadAt.reset();
    if (dead)
    {
        LOG(fmt("body.target_dead hp=%.1f ref=%s retry_s=5", hp, ostrd(T.ref).c_str()));
        tg_note("dead", hp);
        if (FL("bodysafe", 1) != 1)
            hide_actor(T.pawn, true);
        pup_flash_clear(T);
        T.pawn.reset();
        T.path.reset();
        T.setup = false;
        T.tgtNoColl = false;
        T.ref.reset();
        T.retryAt = now + 5;
        return;
    }
    if (T.ref && hp < *T.ref - 0.05 && remote_down())
        T.ignored += *T.ref - hp;
    else if (T.ref && hp < *T.ref - 0.05)
    {
        m01::Dmg &D = s.dmg;
        double amount = (*T.ref - hp) * FL("dmgscale", 1);
        lg::HitIn hi;
        hi.ref = *T.ref;
        hi.hp = hp;
        hi.now = now;
        hi.px = pos.x;
        hi.py = pos.y;
        hi.pz = pos.z;
        hi.jump_until = s.jumpUntil;
        hi.quiet = g.quiet;
        hi.shot = g.shot;
        auto why = lg::hit_why(C, hi, amount, T.realAt);
        if (why)
        {
            D.dropped++;
            if (D.dropped <= 20 || D.dropped % 50 == 0)
                LOG(fmt("body.target_dmg_drop why=%s dmg=%.1f dropped=%d", lf_quote(*why).c_str(), amount,
                        (int)D.dropped));
        }
        else
        {
            D.seq++;
            D.total += amount;
            D.list.push_back(m01::DmgEvent{D.seq, amount, now});
            x0::io_urgent("dmg_out");
            hit_tgt(P, T, r, amount, now);
            bool al = false;
            bcall(T.pawn, L"IsAlive", al);
            LOG(fmt("body.target_dmg seq=%d dmg=%.1f hp_from=%.1f hp_to=%.1f total=%.1f alive=%s", (int)D.seq, amount,
                    *T.ref, hp, D.total, tf(al)));
        }
    }
    if (hp < lg::kTgtHp - 0.05)
    {
        Call(T.pawn, L"ForceSetHP").i(L"HP", (int64_t)lg::kTgtHp).run();
        if (fcall(T.pawn, L"GetHP", hpf))
            hp = hpf;
        float b = 0;
        if (fcall(T.pawn, L"GetBleeding", b) && b > 0 && Call(T.pawn, L"ForceSetBleeding").f(L"Bleeding", 0.0f).run())
        {
            T.bleedCleared++;
            float b2 = 0;
            fcall(T.pawn, L"GetBleeding", b2);
            if (T.bleedCleared <= 5 || T.bleedCleared % 50 == 0)
                LOG(fmt("body.target_bleed_clear from=%.2f to=%.2f n=%d", (double)b, (double)b2, T.bleedCleared));
        }
    }
    T.ref = hp;
}
std::vector<Ref> g_wdViews;
double g_wdViewsAt = -1e9;
std::vector<Ref> g_wdNameTbs;
std::vector<int> g_wdNamePrevVis;
bool g_wdNameHidden = false;

int wd_name_slot(const Ref &tb)
{
    for (size_t i = 0; i < g_wdNameTbs.size(); ++i)
        if (g_wdNameTbs[i].same(tb))
            return (int)i;
    return -1;
}

void wounded_prompt_name_restore()
{
    if (!g_wdNameHidden)
        return;
    g_wdNameHidden = false;
    for (size_t i = 0; i < g_wdNameTbs.size(); ++i)
        if (valid(g_wdNameTbs[i]))
            Call(g_wdNameTbs[i], L"SetVisibility").i(L"InVisibility", g_wdNamePrevVis[i]).run();
    g_wdNameTbs.clear();
    g_wdNamePrevVis.clear();
}

// UE rewrites the prompt text from the prototype's NameTextKey every frame, so blanking at 20 Hz can
// never win the race (the error string flashes back between polls). Re-apply the collapse each frame.
void wounded_prompt_name_frame()
{
    if (!g_wdNameHidden)
        return;
    for (const Ref &tb : g_wdNameTbs)
    {
        if (!valid(tb))
            continue;
        x0::text_set(tb, "");
        Call(tb, L"SetVisibility").i(L"InVisibility", 1).run();
    }
}

// Downed peer's prompt has no NameTextKey (game shows an error string): blank + collapse NameText, restore after.
void wounded_prompt_name_tick(double now)
{
    int readyCount = 0;
    for (int v = 0; v < x0::kMaxClients; ++v)
        if (m01::wounded_prompt_ready(v))
            ++readyCount;
    Ref lp = local_pawn();
    if (readyCount == 0 || !valid(lp))
    {
        wounded_prompt_name_restore();
        return;
    }
    Ref tgt = ocall(lp, L"GetInteractionTarget");
    Ref ia = ocall(lp, L"GetInteractedActor");
    Ref ic = ocall(lp, L"GetInteractedComponent");
    Ref icOwn = valid(ic) ? ocall(ic, L"GetOwner") : Ref{};
    int matchedV = -1, fallbackV = -1;
    Vec3 me;
    const bool hasMe = local_pos(me);
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        if (!m01::wounded_prompt_ready(v))
            continue;
        const Body &P = VW(v).pup;
        if ((valid(tgt) && tgt.same(P.pawn)) || (valid(ia) && ia.same(P.pawn)) || (valid(ic) && ic.same(P.whc)) ||
            (valid(icOwn) && icOwn.same(P.pawn)))
        {
            matchedV = v;
            break;
        }
        // fallback: GetInteractionTarget may not report the wounded pawn; a downed peer within 350 cm counts
        if (fallbackV < 0 && hasMe && P.pos.has && std::hypot(me.x - P.pos.x, me.y - P.pos.y) < 350.0 &&
            std::fabs(me.z - P.pos.z) < 200.0)
            fallbackV = v;
    }
    // The co-located Nola_RemoteTarget hit proxy is one of our own bodies, not "another actor".
    // Treating it as one restored the widget text every poll and let the empty-NameTextKey string in.
    const bool other = lg::wd_other_actor(valid(tgt), valid(tgt) && is_body(tgt), valid(ia), valid(ia) && is_body(ia),
                                          valid(icOwn), valid(icOwn) && is_body(icOwn));
    if (now - g_wdViewsAt >= 0.25)
    {
        g_wdViewsAt = now;
        g_wdViews = x0::all_of(L"InteractView");
    }
    bool anyVisible = false;
    for (const Ref &iv : g_wdViews)
        if (valid(iv) && x0::call_b(iv, L"IsVisible", false))
        {
            anyVisible = true;
            break;
        }
    if (!lg::wd_prompt_show(matchedV >= 0, fallbackV >= 0, other, anyVisible))
    {
        wounded_prompt_name_restore();
        return;
    }
    // Blank + collapse NameText on every prompt instance the player can see; the game also mirrors the
    // HUD in more than one widget tree, so a single first_of() instance was not always the live one.
    bool found = false;
    for (const Ref &iv : g_wdViews)
    {
        if (!valid(iv))
            continue;
        Ref nameTb = pref(iv, "NameText");
        if (!valid(nameTb))
            continue;
        const bool ours = wd_name_slot(nameTb) >= 0;
        Call gv(nameTb, L"GetVisibility");
        const int vis = gv.run() ? (int)gv.ri() : 3;
        if (ours && vis == 1)
        {
            found = true;
            continue;
        }
        if (!ours && vis == 1)
            continue;
        if (!x0::call_b(iv, L"IsVisible", false))
            continue;
        found = true;
        if (ours)
            continue;
        if ((int)g_wdNameTbs.size() < 8)
        {
            g_wdNameTbs.push_back(nameTb);
            g_wdNamePrevVis.push_back(vis);
        }
    }
    if (!found)
    {
        wounded_prompt_name_restore();
        return;
    }
    g_wdNameHidden = true;
    wounded_prompt_name_frame();
}
} // namespace detail
} // namespace s2m_bodies
