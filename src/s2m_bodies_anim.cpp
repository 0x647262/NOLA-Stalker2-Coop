#include "nola_seh.h"
#include "s2m_bodies_internal.h"
#include "s2m_bodies.h"

namespace s2m_bodies
{
namespace detail
{

void cm_off(Body &P, double now)
{
    St &g = S();
    Pl &s = V();
    bool want = FL("pupcmoff", 0) == 1 && !pm_vel();
    if (!valid(P.pawn))
        return;
    uint64_t addr = P.pawn.address();
    if (s.hasCmo && s.cmo.addr != addr)
        s.hasCmo = false;
    if (!want)
    {
        if (s.hasCmo)
        {
            Ref cm = pref(P.pawn, "CharacterMovement");
            bool ok = valid(cm) && Call(cm, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
            LOG(fmt("body.pupcmoff ok=%d act=restore", ok ? 1 : 0));
            s.hasCmo = false;
        }
        return;
    }
    Ref cm = pref(P.pawn, "CharacterMovement");
    if (!valid(cm))
        return;
    bool on = true;
    bcall(cm, L"IsComponentTickEnabled", on);
    if (s.hasCmo)
    {
        s.cmo.a = P.pawn;
        s.cmo.at = now;
    }
    if (s.hasCmo && !on)
        return;
    x0::call0(cm, L"StopMovementImmediately");
    bool ok = Call(cm, L"SetComponentTickEnabled").b(L"bEnabled", false).run();
    if (!s.hasCmo)
    {
        s.hasCmo = true;
        s.cmo = Cmo{addr, P.pawn, now, 0};
        std::string cn = x0::class_name(cm);
        g.cmoN++;
        LOG(fmt("body.pupcmoff ok=%d act=disable count=%d cls=%s was_on=%d", ok ? 1 : 0, g.cmoN, cn.c_str(),
                on ? 1 : 0));
    }
    else
    {
        s.cmo.back++;
        g.cmoBack++;
        if (s.cmo.back <= 5 || s.cmo.back % 50 == 0)
            LOG(fmt("body.pupcmoff ok=%d act=redisable count=%d total=%d", ok ? 1 : 0, s.cmo.back, g.cmoBack));
    }
}

void pup_uro(Body &P)
{
    bool want = FL("avuro", 1) == 1;
    Ref m = pref(P.pawn, "Mesh");
    if (!valid(m))
        return;
    if (want)
    {
        if (P.uroFor.same(P.pawn) && P.uroMesh.same(m))
            return;
        P.uroBool = true;
        P.uroVis = 1;
        x0::prop(m, "bEnableUpdateRateOptimizations", P.uroBool);
        x0::prop(m, "VisibilityBasedAnimTickOption", P.uroVis);
        P.uroFor = P.pawn;
        P.uroMesh = m;
        bool a = x0::prop_set<bool>(m, "bEnableUpdateRateOptimizations", false);
        bool b = x0::prop_set<uint8_t>(m, "VisibilityBasedAnimTickOption", (uint8_t)0);
        LOG(fmt("body.puppet_uro act=disable uro_from=%d uro_ok=%d vis_from=%d vis_ok=%d", (int)P.uroBool, (int)a,
                (int)P.uroVis, (int)b));
    }
    else
    {
        if (!P.uroFor.same(P.pawn))
            return;
        if (P.uroMesh.same(m))
        {
            x0::prop_set<bool>(m, "bEnableUpdateRateOptimizations", P.uroBool);
            x0::prop_set<uint8_t>(m, "VisibilityBasedAnimTickOption", P.uroVis);
        }
        P.uroFor.reset();
        P.uroMesh.reset();
        LOG(fmt("body.puppet_uro act=restore uro=%d vis=%d", (int)P.uroBool, (int)P.uroVis));
    }
}

void pup_anim(Body &P)
{
    if (FL("pupanimbp", 0) != 1)
        return;
    if (!P.abpFor.same(P.pawn) && !P.state && FL("pupnoreinit", 0) == 1 && human_anim(P.pawn))
    {
        P.abpFor = P.pawn;
        LOG("body.puppet_animbp act=keep why=already_active");
    }
    if (!P.abpFor.same(P.pawn) || P.state)
    {
        LOG(fmt("body.puppet_animbp act=keep human=%d prev=%s", human_anim(P.pawn) ? 1 : 0,
                P.state ? P.state->c_str() : "nil"));
        P.abpFor = P.pawn;
        P.state.reset();
    }
    if (FL("pupabpstill", 0) == 1 && !pm_vel())
    {
        Ref cm = pref(P.pawn, "CharacterMovement");
        uint8_t mm = 0;
        if (valid(cm) && x0::prop<uint8_t>(cm, "MovementMode", mm) && mm != 0)
            x0::call0(cm, L"DisableMovement");
    }
}

void pm_clip_stop(Pm &Q, const Ref &ai)
{
    if (valid(ai))
    {
        if (valid(Q.mon) && x0::is_a(Q.mon, L"AnimMontage"))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", (float)FL("pablendout", 0.25)).o(L"Montage", Q.mon).run();
        std::wstring slot = W(x0::fs("pupmvslot", "DefaultSlot"));
        Call(ai, L"StopSlotAnimation")
            .f(L"InBlendOutTime", (float)FL("pablendout", 0.25))
            .n(L"SlotNodeName", slot.c_str())
            .run();
    }
    Q.clip.reset();
    Q.mon.reset();
    Q.clipAI = 0;
}
void pm_off(Body &P)
{
    Pm Q = P.pm;
    P.pm = Pm{};
    if (!(Q.on && Q.pawn.same(P.pawn) && valid(P.pawn)))
        return;
    Ref ai = pm_ai(P);
    std::vector<std::string> r;
    if (Q.clip)
    {
        pm_clip_stop(Q, ai);
        r.push_back("clip_stopped=1");
    }
    if (Q.rm > 0 && valid(ai) && Q.rm0)
    {
        bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)*Q.rm0);
        r.push_back(fmt("rm_mode=%lld rm_ok=%d", (long long)*Q.rm0, ok ? 1 : 0));
    }
    std::string j;
    for (size_t i = 0; i < r.size(); i++)
        j += (i ? " " : "") + r[i];
    LOG(j.empty() ? std::string("body.pupmove act=off") : "body.pupmove act=off " + j);
}
Ref seq_asset(std::string_view full)
{
    auto it = g_seqs.find(full);
    if (it != g_seqs.end() && valid(it->second))
        return it->second;
    if (g_paMiss.count(full))
        return Ref{};
    Ref q = asset(full);
    if (valid(q))
    {
        if (it != g_seqs.end())
            it->second = q;
        else
            g_seqs.emplace(std::string(full), q);
    }
    else
    {
        g_paMiss.emplace(full);
        LOG("body.anim_clip ok=0 path=" + lf_quote(full));
    }
    return q;
}
bool wrl_play(Body &P, double at)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]) || !x0::is_a(P.wcomps[0], L"SkeletalMeshComponent"))
        return false;
    Ref wq = seq_asset(P.wrlPath);
    if (!valid(wq))
        return false;
    if (FL("pwrlgun", 1) != 1)
        return true;
    Call pc(P.wcomps[0], L"PlayAnimation");
    pc.o(L"NewAnimToPlay", wq).b(L"bLooping", false);
    bool ok = pc.run();
    if (ok)
        Call(P.wcomps[0], L"SetPlayRate").f(L"Rate", 1.0f).run();
    if (ok && at > 0.05)
        Call(P.wcomps[0], L"SetPosition").f(L"InPos", (float)at).b(L"bFireNotifies", false).run();
    return ok;
}
bool wsh_gun_play(Body &P, const char *path, double rate)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]) || !x0::is_a(P.wcomps[0], L"SkeletalMeshComponent"))
        return false;
    Ref wq = seq_asset(path);
    if (!valid(wq))
        return false;
    Call pc(P.wcomps[0], L"PlayAnimation");
    pc.o(L"NewAnimToPlay", wq).b(L"bLooping", false);
    bool ok = pc.run();
    if (ok)
        Call(P.wcomps[0], L"SetPlayRate").f(L"Rate", (float)rate).run();
    return ok;
}
void wrl_start(Body &P, const lg::WrlEnt &e, const std::string &tok, const std::string &fam)
{
    double now = x0::now();
    P.wrlPath = e.wpn;
    P.wrlSlot.clear();
    P.wrlMon.reset();
    P.wrlT0 = now;
    P.wrlUntil = now + e.len / (e.rate > 0 ? e.rate : 1.0);
    bool ok = wrl_play(P, 0);
    if (!ok)
        P.wrlUntil = 0;
    P.wrlAdd = lg::wrl_chr(C, &e) != nullptr || lg::wrl_ms(C, &e, fam) != nullptr;
    P.rdN = 0;
    LOG(fmt("body.anim_reload ok=%d tok=%s skel=%s clip=%s len_s=%.2f", ok ? 1 : 0, tok.c_str(), e.skel,
            lg::leaf_of(e.wpn, '.').c_str(), e.len));
}

Ref pa_asset(const std::string &rel)
{
    std::string full = lg::pa_path(rel);
    auto it = g_seqs.find(full);
    if (it != g_seqs.end() && valid(it->second))
        return it->second;
    if (g_paMiss.count(full))
        return Ref{};
    Ref q = asset(full);
    if (valid(q))
        g_seqs[full] = q;
    else
    {
        g_paMiss.insert(full);
        LOG("body.anim_clip ok=0 path=" + lf_quote(full));
    }
    return q;
}
std::string ostrs(const std::optional<std::string> &s)
{
    return s ? *s : std::string("nil");
}

void pa_overlay(Pm &Q, const Ref &ai, const std::vector<lg::PaOv> &want)
{
    std::set<std::string> keep;
    for (const auto &w : want)
    {
        keep.insert(w.slot);
        Pm::Ov &o = Q.ov[w.slot];
        std::string key = w.rel + "|" + w.prof + "|" + w.keyExtra;
        if (o.bad >= 5 || (o.key == key && o.ai == ai.address() && valid(o.mon)))
            continue;
        Ref q = pa_asset(w.rel);
        Ref bp = asset("/Game/_STALKER2/SkeletalMeshes/SK_stalker_Skeleton.SK_stalker_Skeleton:" + w.prof);
        if (!valid(q) || !valid(bp))
        {
            o.bad = 5;
            LOG(fmt("body.anim_layer ok=0 why=missing_asset slot=%s prof=%s clip=%d bp=%d", w.slot.c_str(),
                    w.prof.c_str(), valid(q) ? 1 : 0, valid(bp) ? 1 : 0));
            continue;
        }
        uint8_t in[0x20] = {}, out[0x20] = {};
        uint64_t bpa = bp.address();
        float bt = (float)FL("padetovbt", 0.25);
        std::memcpy(in, &bpa, 8);
        std::memcpy(in + 0x10, &bt, 4);
        std::memcpy(out, &bpa, 8);
        std::memcpy(out + 0x10, &bt, 4);
        std::wstring ws = W(w.slot);
        Call c(ai, L"PlaySlotAnimationAsDynamicMontage_WithBlendSettings");
        c.o(L"Asset", q)
            .n(L"SlotNodeName", ws.c_str())
            .raw(L"BlendInSettings", in, 0x20)
            .raw(L"BlendOutSettings", out, 0x20)
            .f(L"InPlayRate", 1.0f)
            .i(L"LoopCount", w.loop)
            .f(L"BlendOutTriggerTime", -1.0f)
            .f(L"InTimeToStartMontageAt", 0.0f);
        bool ok = c.run();
        Ref mon = ok ? c.ro() : Ref{};
        if (!(ok && valid(mon)))
            o.bad++;
        o.key = key;
        o.mon = mon;
        o.ai = ai.address();
        LOG(fmt("body.anim_layer ok=%d act=start slot=%s clip=%s prof=%s mon=%d", ok ? 1 : 0, w.slot.c_str(),
                lg::leaf_of(w.rel, '/').c_str(), w.prof.c_str(), valid(mon) ? 1 : 0));
    }
    for (auto it = Q.ov.begin(); it != Q.ov.end();)
    {
        if (keep.count(it->first))
        {
            ++it;
            continue;
        }
        if (valid(ai) && !it->second.key.empty())
        {
            std::wstring ws = W(it->first);
            Call(ai, L"StopSlotAnimation")
                .f(L"InBlendOutTime", (float)FL("padetovbt", 0.25))
                .n(L"SlotNodeName", ws.c_str())
                .run();
            LOG("body.anim_layer act=stop slot=" + it->first);
        }
        it = Q.ov.erase(it);
    }
}
RoHook &roh(int v = g_cv)
{
    static std::array<RoHook, x0::kMaxClients> h;
    return h[std::clamp(v, 0, x0::kMaxClients - 1)];
}
const uint8_t kFinBoneSig[] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0xe8};
uint64_t g_finTramp = 0;
x0::hot::Detour *g_finDet = nullptr;
bool g_finTried = false;
bool fin_sig_ok(const uint8_t *p)
{
    __try
    {
        return std::memcmp(p, kFinBoneSig, sizeof kFinBoneSig) == 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
std::atomic<uint64_t> g_abSrc{0}, g_abSrcCalls{0};
std::atomic<bool> g_finShuttingDown{false};
void fin_detour(uint8_t *m)
{
    if (g_finShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<void (*)(uint8_t *)>(g_finTramp)(m);
        return;
    }
    if ((uint64_t)m == g_abSrc.load(std::memory_order_relaxed))
        g_abSrcCalls.fetch_add(1, std::memory_order_relaxed);
    bool flip = (m[0x771] & 2) != 0;
    reinterpret_cast<void (*)(uint8_t *)>(g_finTramp)(m);
    if (!flip || g_finShuttingDown.load(std::memory_order_acquire))
        return;
    ro_post(m);
    ln_post(m);
    ab_post(m);
}
bool fin_install()
{
    if (g_finDet)
        return true;
    if (g_finTried)
        return false;
    g_finTried = true;
    uint8_t *b = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
    if (!fin_sig_ok(b + kFinBone))
    {
        LOG("body.fin_hook ok=0 why=sig_mismatch rva=0x96a08");
        return false;
    }
    g_finDet = new x0::hot::Detour((uint64_t)(b + kFinBone), (uint64_t)&fin_detour, &g_finTramp);
    if (!g_finDet->hook())
    {
        delete g_finDet;
        g_finDet = nullptr;
        g_finTramp = 0;
        LOG("body.fin_hook ok=0 why=detour_failed rva=0x96a08");
        return false;
    }
    LOG("body.fin_hook ok=1 rva=0x96a08");
    return true;
}
std::unordered_map<uint64_t, RoSkel> g_roSk;
uint64_t g_roSkEpoch = 0;
std::map<std::string, std::map<int, ro::Loc>> g_roCap;
int g_roCapGen = 0;

ro::Tf *ro_buf(uint8_t *m, int n)
{
    int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
    if (ri < 0 || ri > 1)
        return nullptr;
    RoArr *a = reinterpret_cast<RoArr *>(m + 0x598 + ri * 0x10);
    if (!a->p || a->n != n)
        return nullptr;
    return a->p;
}
bool ro_cap_do(uint8_t *m, RoHook &h)
{
    ro::Tf *b = ro_buf(m, h.n);
    if (!b)
        return false;
    h.cap = ro::capture(b, h.n, h.capPick);
    return true;
}
bool ro_cap_seh(uint8_t *m, RoHook &h)
{
    __try
    {
        return ro_cap_do(m, h);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
bool ro_apply_seh(uint8_t *m, RoHook &h)
{
    __try
    {
        ro::Tf *b = ro_buf(m, h.n);
        if (!b)
            return false;
        ro::apply(b, h.n, h.par, h.tg);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
std::atomic<uint64_t> g_roLkMiss{0}, g_lnLkMiss{0}, g_abLkMiss{0};

void ro_post(uint8_t *m)
{
    const uint64_t ma = (uint64_t)m;
    for (int i = 0; i < x0::kMaxClients; ++i)
    {
        RoHook &h = roh(i);
        if (h.mesh.load(std::memory_order_relaxed) != ma)
            continue;
        std::unique_lock<std::mutex> g(h.mu, std::try_to_lock);
        if (!g.owns_lock())
        {
            g_roLkMiss.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (h.mesh.load(std::memory_order_relaxed) != ma || GetTickCount64() - h.at > 500)
            return;
        if (h.capReq && !h.capDone && ro_cap_seh(m, h))
            h.capDone = true;
        if (h.tg.empty())
            return;
        h.hits++;
        if (ro_apply_seh(m, h))
            h.done++;
        return;
    }
}
const ro::Skel *ro_skel(const Ref &mesh)
{
    uint64_t ep = x0::local_world_epoch();
    if (ep != g_roSkEpoch)
    {
        g_roSk.clear();
        g_roSkEpoch = ep;
    }
    uint64_t a = mesh.address();
    auto it = g_roSk.find(a);
    if (it != g_roSk.end() && valid(it->second.m))
        return it->second.bad ? nullptr : &it->second.k;
    if (g_roSk.size() >= 16)
        g_roSk.clear();
    RoSkel &sk = g_roSk[a];
    sk = RoSkel{};
    sk.mesh = a;
    sk.m = mesh;
    sk.bad = true;
    Call cn(mesh, L"GetNumBones");
    int n = cn.run() ? (int)cn.ri() : 0;
    if (n <= 0 || n > 1024)
        return nullptr;
    ro::Skel k;
    k.names.resize(n);
    k.par.assign(n, -1);
    for (int i = 0; i < n; i++)
    {
        Call c(mesh, L"GetBoneName");
        c.i(L"BoneIndex", i);
        if (c.run())
            k.names[i] = c.rn();
    }
    for (int i = 0; i < n; i++)
    {
        if (k.names[i].empty())
            continue;
        std::wstring wn = W(k.names[i]);
        Call c(mesh, L"GetParentBone");
        c.n(L"BoneName", wn.c_str());
        std::string pn = c.run() ? c.rn() : std::string();
        if (pn.empty() || pn == "None")
            continue;
        k.par[i] = k.idx(pn);
    }
    int hr = ro::hand_r(k), cr = ro::clav(k, hr), hl = hr >= 0 ? k.idx(ro::mirror(k.names[hr])) : -1,
        cl = ro::clav(k, hl);
    int w = k.idx("jnt_r_weapon"), itb = k.idx("jnt_item");
    auto nm = [&](int i) {
        return i >= 0 ? k.names[i] + "<" + (k.par[i] >= 0 ? k.names[k.par[i]] : std::string("-")) : std::string("?");
    };
    LOG(fmt("body.ro_skel bones=%d hand_r=%s clav_r=%s hand_l=%s clav_l=%s wpn=%s item=%s", n, nm(hr).c_str(),
            nm(cr).c_str(), nm(hl).c_str(), nm(cl).c_str(), nm(w).c_str(), nm(itb).c_str()));
    if (FL("parobones", 0) == 1)
        for (int i = 0; i < n; i++)
            LOG(fmt("body.ro_bone idx=%d name=%s parent=%d", i, k.names[i].c_str(), k.par[i]));
    if (hr < 0 || cr < 0)
        return nullptr;
    sk.k = std::move(k);
    sk.bad = false;
    return &sk.k;
}
void ro_tick(Body &P, const std::string &rh, bool detBase, const std::string &use, bool isAc, bool artBase = false)
{
    double now = x0::now();
    double dt = P.roAt > 0 ? std::min(0.2, now - P.roAt) : 0;
    P.roAt = now;
    std::vector<std::string> want = ro::fams(C, rh, P.det.has_value(), use, isAc, detBase, P.art.has_value(), artBase);
    std::string sf;
    std::string samp = FS("parosamp");
    if (ro::samp_clip(samp))
    {
        sf = ro::samp_fam(samp);
        want.clear();
    }
    P.roPt = std::find(want.begin(), want.end(), "pt") != want.end() && FL("parosock", 1) == 1;
    ro::weights(P.roA, want, dt, FL("parobt", 0.2));
    if (P.roA.empty() && sf.empty() && !g_finDet)
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh) || !fin_install())
        return;
    const ro::Skel *sk = ro_skel(mesh);
    if (!sk)
        return;
    RoHook &h = roh();
    std::vector<ro::Tgt> tg;
    int cm = (int)FL("paroclav", 2);
    for (int ord = 0; ord < 2; ord++)
        for (const auto &[f, a] : P.roA)
        {
            if ((f == "pt") != (ord == 0))
                continue;
            auto ci = g_roCap.find(f);
            std::vector<ro::Tgt> t = ro::targets(*sk, f, ci != g_roCap.end() ? &ci->second : nullptr, cm);
            if (ro::item_free(C, f, P.det.has_value() && !P.art.has_value()))
                ro::drop_bone(t, sk->idx("jnt_item"));
            for (auto &x : t)
                x.w = a;
            tg.insert(tg.end(), t.begin(), t.end());
        }
    std::string rk = ro::key(want);
    std::string lk = rk + "#" + std::to_string(tg.size());
    if (lk != P.roLog)
    {
        P.roLog = lk;
        LOG(fmt("body.ro_pose item=%s det=%d state=%s fams=%s bones=%d done=%llu hits=%llu",
                rh.empty() ? "-" : rh.c_str(), P.det.has_value() ? 1 : 0, use.c_str(), rk.empty() ? "-" : rk.c_str(),
                (int)tg.size(), (unsigned long long)h.done.load(), (unsigned long long)h.hits.load()));
    }
    std::lock_guard<std::mutex> g(h.mu);
    if (h.mesh.load(std::memory_order_relaxed) != mesh.address())
    {
        h.capReq = false;
        h.capDone = false;
    }
    h.mesh.store(mesh.address(), std::memory_order_relaxed);
    h.n = (int)sk->names.size();
    h.par = sk->par;
    h.tg = std::move(tg);
    h.at = GetTickCount64();
    if (sf.empty())
    {
        P.roSamp.clear();
        h.capReq = false;
        return;
    }
    if (P.roSamp != samp)
    {
        P.roSamp = samp;
        P.roSampAt = now + FL("parosampt", 1.5);
        h.capReq = false;
        h.capDone = false;
        return;
    }
    if (!h.capReq && now >= P.roSampAt && P.roSampAt > 0)
    {
        h.capPick = ro::pick(*sk, sf, (int)FL("paroclav", 2));
        h.capReq = true;
        h.capDone = false;
        return;
    }
    if (h.capReq && h.capDone)
    {
        std::map<int, ro::Loc> m;
        for (size_t i = 0; i < h.capPick.bones.size() && i < h.cap.size(); i++)
        {
            int b = h.capPick.bones[i];
            const ro::Loc &l = h.cap[i];
            m[b] = l;
            LOG(fmt("body.ro_cap samp=%s fam=%s%s bone=%s q=%.6f,%.6f,%.6f,%.6f t=%.4f,%.4f,%.4f", samp.c_str(),
                    sf.c_str(), b == h.capPick.rot ? "h" : "", sk->names[b].c_str(), l.q[0], l.q[1], l.q[2], l.q[3],
                    l.t[0], l.t[1], l.t[2]));
        }
        LOG(fmt("body.ro_cap_done samp=%s bones=%d", samp.c_str(), (int)m.size()));
        g_roCap[sf] = std::move(m);
        g_roCapGen++;
        h.capReq = false;
        P.roSampAt = 0;
    }
}
double lh_clip(const char *st, const std::string &fam, double def)
{
    const lg::PaEnt *e = lg::ac_ent(st, fam);
    Ref q = e ? pa_asset(e->rel) : Ref{};
    float len = 0;
    return valid(q) && fcall(q, L"GetPlayLength", len) && len > 0.1f ? (double)len : def;
}
bool pa_play_anim(const Ref &ai, const Ref &q, const std::string &slotName, float bi, float bo, float rate,
                  int loopCount, Ref &outMon, bool stopAll = false)
{
    outMon.reset();
    if (!(valid(ai) && valid(q)))
        return false;
    if (x0::is_a(q, L"AnimMontage"))
    {
        Call mc(ai, L"Montage_Play");
        mc.o(L"MontageToPlay", q)
            .f(L"InPlayRate", rate)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", stopAll);
        if (!mc.run() || mc.rf() <= 0.0f)
            return false;
        outMon = q;
        return true;
    }
    std::wstring sw = W(slotName);
    Call c(ai, L"PlaySlotAnimationAsDynamicMontage");
    c.o(L"Asset", q)
        .n(L"SlotNodeName", sw.c_str())
        .f(L"BlendInTime", bi)
        .f(L"BlendOutTime", bo)
        .f(L"InPlayRate", rate)
        .i(L"LoopCount", loopCount)
        .f(L"BlendOutTriggerTime", -1.0f)
        .f(L"InTimeToStartMontageAt", 0.0f);
    if (!c.run())
        return false;
    outMon = c.ro();
    return valid(outMon);
}
void pa_clips(Body &P, Pm &Q, const Ref &ai, double speed, double vx, double vy, const lg::RSnap &r)
{
    if (Q.clipBad >= 5)
        return;
    double now = x0::now();
    lg::pa_turn_feed(C, Q.pa, r.yaw, r.t, r.recv, now);
    auto turn = lg::yaw_hold_turn(C, P.yh, lg::pa_turn_now(Q.pa, now));
    std::optional<double> secYaw = r.yaw;
    lg::Mv mv = mv_view(now, &secYaw);
    std::string sec = lg::pa_sector(secYaw, vx, vy, speed);
    std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : (!P.pendFam.empty() ? P.pendFam : std::string("bh"));
    auto pk = lg::pa_pick(C, speed, sec, mv.c && *mv.c == "1", lg::pa_aim_mv(C, mv.a, fam, speed), mv.f && *mv.f == "1",
                          turn, lg::mv_ladder(mv));
    std::string st = lg::pa_pistol_run(C, pk.first, sec, speed, fam);
    lg::pa_hold(C, Q.pa, st, pk.second);
    P.paFace = *Q.pa.face;
    P.paSt = Q.pa.st;
    std::optional<std::string> atok = mv.act;
    auto id = lg::ac_rx(C, P.acRx, mv.act);
    if (!id)
    {
        id = lg::hit_local(C, P.hitTok);
        if (id)
            atok = std::string(*id) + "h" + lg::inum(P.hitSeq);
    }
    P.hitTok.reset();
    if (const char *hw = lg::cust_hold_step(C, P.ch, mv.act, now - r.recv, now))
        LOG(fmt("body.anim_hold_cust why=%s id=%s tok=%s upper=%d dt_s=%.1f", lf_quote(hw).c_str(), P.ch.id.c_str(),
                P.ch.tok.c_str(), P.ch.upper ? 1 : 0, now - P.ch.t0));
    if (P.ch.on)
    {
        std::string hs = "ac" + P.ch.id;
        if (P.ch.upper)
        {
            P.ovAcSt = hs;
            P.ovAcTok = P.ch.tok;
            P.ovAcUntil = now + 1.0;
        }
        else
        {
            P.acSt = hs;
            P.acTok = P.ch.tok;
            P.acRel = nullptr;
            P.acUntil = now + 1.0;
        }
        if (id && *id == P.ch.id)
            id.reset();
    }
    else if (!P.ch.id.empty())
    {
        std::string hs = "ac" + P.ch.id;
        if (P.ch.upper)
        {
            if (P.ovAcSt && *P.ovAcSt == hs)
            {
                P.ovAcSt.reset();
                P.ovAcTok.reset();
                P.ovAcUntil = 0;
            }
        }
        else if (P.acSt && *P.acSt == hs)
        {
            P.acSt.reset();
            P.acTok.reset();
            P.acUntil = 0;
            P.acRel = nullptr;
        }
        P.ch.id.clear();
    }
    bool lightHit = id && id->size() == 2 && (*id)[0] == 'q' && FL("pahitup", 1) == 1;
    if (lightHit)
    {
        std::string as = "ac" + *id;
        const lg::PaEnt *ae = lg::ac_ent(as, fam);
        Ref aq = ae ? pa_asset(ae->rel) : Ref{};
        if (valid(aq))
        {
            std::string hslot = x0::fs("pahitslot", "ContextualSlot");
            Ref hmon;
            bool hok = pa_play_anim(ai, aq, hslot, (float)FL("pahitbi", 0.1), (float)FL("pahitbo", 0.3), 1.0f, 1, hmon);
            if (hok)
                Q.ov.erase(hslot);
            LOG(fmt("body.anim_hit ok=%d tok=%s fam=%s slot=%s clip=%s mon=%d", hok ? 1 : 0, atok->c_str(), fam.c_str(),
                    hslot.c_str(), lg::leaf_of(ae->rel, '/').c_str(), valid(hmon) ? 1 : 0));
        }
        else
            LOG(fmt("body.anim_hit ok=0 why=no_clip tok=%s fam=%s", atok->c_str(), fam.c_str()));
        id.reset();
    }
    if (id && *id == "rv")
    {
        pup_rev_start(P, Q, ai, now);
        return;
    }
    if (id && *id == "lh")
    {
        if (P.pda.ph)
        {
            LOG(fmt("body.anim_pda_cut pda_tok=%s by_tok=%s", P.pda.tok.c_str(), atok.value_or("unknown").c_str()));
            pup_pda_clear(P);
        }
        double il = lh_clip("acli", fam, 2.4);
        lg::lh_go(P.lh, atok.value_or(""), now, lg::lh_len(C, il));
        LOG(fmt("body.anim_loot_start tok=%s intro_s=%.2f fam=%s", atok->c_str(), il, fam.c_str()));
        id.reset();
    }
    else if (id && P.lh.ph)
    {
        LOG(fmt("body.anim_loot_cut loot_tok=%s by_tok=%s", P.lh.tok.c_str(), atok.value_or("unknown").c_str()));
        P.lh = lg::LhRx{};
    }
    if (id && *id == "pd")
    {
        double il = lh_clip("acpi", fam, 3.07);
        lg::lh_go(P.pda, atok.value_or(""), now, lg::lh_len(C, il));
        LOG(fmt("body.anim_pda_start tok=%s intro_s=%.2f fam=%s", atok->c_str(), il, fam.c_str()));
        id.reset();
    }
    else if (id && P.pda.ph)
    {
        LOG(fmt("body.anim_pda_cut pda_tok=%s by_tok=%s", P.pda.tok.c_str(), atok.value_or("unknown").c_str()));
        pup_pda_clear(P);
    }
    const lg::WrlEnt *we = id ? lg::wrl_pick(C, *id, P.wskel) : nullptr;
    if (we)
        wrl_start(P, *we, atok.value_or(""), fam);
    if (id)
    {
        const lg::PaEnt *le = lg::ac_ent("ac" + *id, fam);
        const char *ms = lg::wrl_ms(C, we, fam);
        const char *wc = ms ? ms : lg::wrl_chr(C, we);
        Ref lq = wc ? seq_asset(wc) : Ref{};
        if (!valid(lq))
        {
            ms = nullptr;
            lq = le ? pa_asset(le->rel) : Ref{};
        }
        else
            le = nullptr;
        std::string lname = le ? lg::leaf_of(le->rel, '/') : lg::leaf_of(wc ? wc : "", '.');
        uint8_t at = 0;
        bool hasAt = valid(lq) && x0::prop<uint8_t>(lq, "AdditiveAnimType", at);
        if (valid(lq) && (ms || lg::ac_layer(C, hasAt ? (int)at : 0)))
        {
            std::string ls = ms ? x0::fs("pwrlslot", "FullBody") : x0::fs("paaddslot", "ContextualSlot");
            Ref lmon;
            bool lok = pa_play_anim(ai, lq, ls, (float)FL("paaddbi", 0.2), (float)FL("paaddbo", 0.25), 1.0f, 1, lmon);
            if (lok && *id == "rl")
            {
                P.wrlSlot = ls;
                if (valid(lmon) && x0::is_a(lmon, L"AnimMontage"))
                    P.wrlMon = lmon;
            }
            LOG(fmt("body.anim_act_add ok=%d tok=%s id=ac%s fam=%s add_type=%d slot=%s clip=%s mon=%d", lok ? 1 : 0,
                    atok->c_str(), id->c_str(), fam.c_str(), (int)at, ls.c_str(), lname.c_str(), valid(lmon) ? 1 : 0));
            id.reset();
        }
    }
    if (id)
    {
        std::string as = "ac" + *id;
        const lg::PaEnt *ae = lg::ac_ent(as, fam);
        const char *br = lg::wrl_body(C, we, fam);
        Ref bq = br ? seq_asset(br) : Ref{};
        if (!valid(bq))
            br = nullptr;
        Ref aq = br ? bq : (ae ? pa_asset(ae->rel) : Ref{});
        if (valid(aq))
        {
            float len = 0;
            double d = (fcall(aq, L"GetPlayLength", len) && len > 0.1f) ? (double)len : FL("pacmax", 3.5);
            double bo = FL("pablendout", 0.25);
            double dd = lg::ac_dur(C, *id, ro::rh_fam(P.wstr.value_or("")) == "kn", std::min(d, FL("pacmax", 3.5)));
            double until = now + (FL("pablendearly", 1) == 1 && dd > 3.0 * bo ? dd - bo : dd);
            const bool upper = lg::ac_is_upper(*id);
            if (upper)
            {
                P.ovAcSt = as;
                P.ovAcTok = atok;
                P.ovAcUntil = until;
            }
            else
            {
                P.acSt = as;
                P.acTok = atok;
                P.acRel = br;
                P.acUntil = until;
            }
            LOG(fmt("body.anim_act tok=%s state=%s fam=%s clip=%s dur_s=%.2f src=%s layer=%s", atok->c_str(),
                    as.c_str(), fam.c_str(), br ? lg::leaf_of(br, '.').c_str() : lg::leaf_of(ae->rel, '/').c_str(),
                    until - now, br ? "wpn_table" : "act_table", upper ? "upper" : "full"));
        }
        else
            LOG(fmt("body.anim_act ok=0 why=no_clip tok=%s fam=%s", atok->c_str(), fam.c_str()));
    }
    if (P.lh.ph)
    {
        int ph0 = P.lh.ph;
        const char *why = lg::lh_rx(C, P.lh, mv.act, now - r.recv, now, lg::lh_len(C, lh_clip("aclo", fam, 2.67)));
        const char *hs = lg::lh_st(P.lh.ph);
        if (hs && !lg::pa_ac_live(C, hs, fam, *Q.pa.st))
        {
            why = "ladder_or_fall";
            P.lh.ph = 0;
            hs = nullptr;
        }
        if (why)
            LOG(fmt("body.anim_loot_phase tok=%s from=%d to=%d why=%s dt_s=%.1f", P.lh.tok.c_str(), ph0, P.lh.ph,
                    lf_quote(why).c_str(), now - P.lh.t0));
        if (hs)
        {
            P.acSt = std::string(hs);
            P.acTok = P.lh.tok;
            P.acUntil = P.lh.ph == 2 ? now + 1 : P.lh.until;
            P.acRel = nullptr;
        }
        else
        {
            P.lh = lg::LhRx{};
            if (P.acSt && lg::lh_is(*P.acSt))
            {
                P.acSt.reset();
                P.acTok.reset();
                P.acUntil = 0;
                P.acRel = nullptr;
            }
        }
    }
    if (P.pda.ph)
    {
        int ph0 = P.pda.ph;
        const char *why = lg::lh_rx(C, P.pda, mv.act, now - r.recv, now, lg::lh_len(C, lh_clip("acpo", fam, 3.23)));
        const char *ps = lg::pd_st(P.pda.ph);
        if (ps && !lg::pa_ac_live(C, ps, fam, *Q.pa.st))
        {
            why = "ladder_or_fall";
            P.pda.ph = 0;
            ps = nullptr;
        }
        if (why)
            LOG(fmt("body.anim_pda_phase tok=%s from=%d to=%d why=%s dt_s=%.1f", P.pda.tok.c_str(), ph0, P.pda.ph,
                    lf_quote(why).c_str(), now - P.pda.t0));
        if (ps)
        {
            P.acSt = std::string(ps);
            P.acTok = P.pda.tok;
            P.acUntil = P.pda.ph == 2 ? now + 1 : P.pda.until;
            P.acRel = nullptr;
        }
        else
        {
            pup_pda_clear(P);
        }
    }
    pup_pda_prop(P, P.pda.ph == 1 || P.pda.ph == 2);
    if (P.acSt && !lg::pa_ac_live(C, *P.acSt, fam, *Q.pa.st))
    {
        P.acSt.reset();
        P.acTok.reset();
        P.acUntil = 0;
        P.acRel = nullptr;
    }
    if (P.ovAcSt && (now >= P.ovAcUntil || !lg::pa_ac_live(C, *P.ovAcSt, fam, *Q.pa.st)))
    {
        P.ovAcSt.reset();
        P.ovAcTok.reset();
        P.ovAcUntil = 0;
    }
    std::string use = lg::pa_use(lg::pa_rl_base(C, *Q.pa.st, P.wrlAdd && x0::now() < P.wrlUntil), P.eqSt, P.eqUntil,
                                 P.acSt, P.acUntil, now);
    bool isAc = P.acSt && use == *P.acSt;
    bool lad = use == "ladder" && FL("paladder", 1) == 1 && FL("paladclip", 1) == 1;
    if (lad)
    {
        int n0 = P.lad.n;
        use = lg::lad_step(C, P.lad, r.seq, r.z, r.t.value_or(r.recv), now);
        if (P.lad.n != n0 && (P.lad.n <= 60 || P.lad.n % 100 == 0))
            LOG(fmt("body.anim_ladder step=%d state=%s vz=%.1f rate=%.2f", P.lad.n, use.c_str(), P.lad.vz, P.lad.rate));
    }
    else
        P.lad = lg::LadSt{};
    lad_hide(P, (lad && FL("paladhide", 1) == 1) || (P.pda.ph != 0) || P.revAnim);
    bool shNew = lg::wsh_new(P.shSeen, g_shN[g_cv]);
    sh_diag(P, shNew);
    if (shNew && FL("pashoot", 1) == 1)
    {
        const lg::WshEnt *se = lg::wsh_pick(C, P.wskel, fam);
        if (se && FL("pashcancel", 1) == 1 && !lad && (!isAc || lg::ac_shoot_cancelable(*P.acSt)) &&
            (now < P.wrlUntil || (P.acSt && lg::ac_shoot_cancelable(*P.acSt))))
        {
            P.wrlUntil = 0;
            P.wrlAdd = false;
            if (!P.wrlSlot.empty())
            {
                std::wstring rslot = W(P.wrlSlot);
                Call(ai, L"StopSlotAnimation").f(L"InBlendOutTime", 0.1f).n(L"SlotNodeName", rslot.c_str()).run();
                P.wrlSlot.clear();
            }
            if (valid(P.wrlMon))
            {
                Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", P.wrlMon).run();
                P.wrlMon.reset();
            }
            if (P.acSt && lg::ac_shoot_cancelable(*P.acSt))
            {
                P.acSt.reset();
                P.acTok.reset();
                P.acUntil = 0;
                P.acRel = nullptr;
            }
            use = lg::pa_use(lg::pa_rl_base(C, *Q.pa.st, false), P.eqSt, P.eqUntil, P.acSt, P.acUntil, now);
            isAc = P.acSt && use == *P.acSt;
            P.rlWant = lg::w_rl_hand(C, P.acSt, isAc, fam);
            if (!P.wcomps.empty() && valid(P.wcomps[0]))
                rl_hand(P);
        }
        bool go = se && lg::wsh_go(now, P.wrlUntil, isAc, lad);
        Ref sq = go ? seq_asset(se->chr) : Ref{};
        bool sok = false, gok = false;
        double srate = (se && se->rate > 0 ? se->rate : 1.0) * FL("pashrk", 1.0);
        if (valid(sq))
        {
            Ref smon;
            sok = pa_play_anim(ai, sq, x0::fs("pashslot", "FullBody"), (float)lg::wsh_blend(C, "pashbi", se->bi),
                               (float)lg::wsh_blend(C, "pashbo", se->bo), (float)srate, 1, smon);
        }
        const char *gp = go ? lg::wsh_gun(C, se, P.wskel) : nullptr;
        if (gp)
            gok = wsh_gun_play(P, gp, srate);
        P.shN++;
        if (P.shN <= 40 || P.shN % 100 == 0)
            LOG(fmt("body.anim_shoot ok=%d count=%d skel=%s fam=%s clip=%s slot=%s gun=%s gun_ok=%d src=%s",
                    sok ? 1 : 0, P.shN, P.wskel.c_str(), fam.c_str(), se ? lg::leaf_of(se->chr, '.').c_str() : "none",
                    x0::fs("pashslot", "FullBody").c_str(), gp ? lg::leaf_of(gp, '.').c_str() : "-", gok ? 1 : 0,
                    !se                          ? "none"
                    : !go                        ? "busy"
                    : se == lg::wsh_ent(P.wskel) ? "exact"
                                                 : "family"));
    }
    Ref q;
    P.rlWant = lg::w_rl_hand(C, P.acSt, isAc, fam);
    std::optional<lg::ClipPick> pick;
    if (const lg::PaEnt *ae = isAc ? nullptr : lg::pa_art(C, use, P.art))
    {
        q = pa_asset(ae->rel);
        if (!valid(q))
        {
            for (const auto &de : lg::kPaDet)
            {
                if (std::strcmp(de.fam, "echo") == 0)
                {
                    q = pa_asset(de.rel);
                    if (valid(q))
                    {
                        ae = &de;
                        break;
                    }
                }
            }
        }
        if (valid(q))
            pick = lg::ClipPick{ae, ae->st};
    }
    if (!pick)
        if (const lg::PaEnt *de = isAc ? nullptr : lg::pa_det(C, use, P.det))
        {
            q = pa_asset(de->rel);
            if (valid(q))
                pick = lg::ClipPick{de, de->st};
        }
    static lg::PaEnt sEnt{"samp", "any", "", 0.0, false};
    if (const char *sc = ro::samp_clip(FS("parosamp")))
    {
        sEnt.rel = sc;
        Ref sq = pa_asset(sc);
        if (valid(sq))
        {
            q = sq;
            pick = lg::ClipPick{&sEnt, "samp"};
            isAc = false;
        }
        else
            LOG(fmt("body.anim_samp ok=0 clip=%s", lf_quote(sc).c_str()));
    }
    static lg::PaEnt rEnt{"acrl", "pt", "", 0.0, false};
    if (!pick && isAc && P.acRel)
    {
        Ref rq = seq_asset(P.acRel);
        if (valid(rq))
        {
            rEnt.rel = P.acRel;
            q = rq;
            pick = lg::ClipPick{&rEnt, use};
        }
    }
    const bool bhHeld =
        P.det.has_value() || P.art.has_value() || (P.pda.ph != 0) || !ro::rh_fam(P.wstr.value_or("")).empty();
    if (!pick)
        pick = lg::pa_clip(
            C, use, fam,
            [&](const lg::PaEnt &e) {
                q = pa_asset(e.rel);
                return valid(q);
            },
            bhHeld);
    if (!pick && isAc)
    {
        P.acSt.reset();
        P.acTok.reset();
        P.acUntil = 0;
        P.acRel = nullptr;
        isAc = false;
        use = lg::pa_use(*Q.pa.st, P.eqSt, P.eqUntil, P.acSt, P.acUntil, now);
        pick = lg::pa_clip(
            C, use, fam,
            [&](const lg::PaEnt &e) {
                q = pa_asset(e.rel);
                return valid(q);
            },
            bhHeld);
    }
    if (!pick)
    {
        Q.clipBad++;
        LOG(fmt("body.anim_state ok=0 why=no_clip state=%s fam=%s fail=%d disabled=%d", Q.pa.st->c_str(), fam.c_str(),
                Q.clipBad, Q.clipBad == 5 ? 1 : 0));
        return;
    }
    const lg::PaEnt &e = *pick->e;
    const bool artBase = P.art.has_value() && (pick->st == "artidle" || pick->st == "dtidle");
    const bool detBase = !P.art.has_value() && pick->st == "dtidle";
    std::optional<lg::PaOv> cuv;
    if (!isAc && P.ovAcSt && now < P.ovAcUntil)
    {
        if (auto rel = lg::ac_rel(P.ovAcSt->substr(2), fam))
            cuv = lg::PaOv{*rel, lg::ov_slot(C, "paptovprof", "upper_body_blend_mask"),
                           lg::ov_slot(C, "padetrslot", "ContextualSlot"), lg::ac_loop(*P.ovAcSt) ? 100000 : 1,
                           P.ovAcTok.value_or("")};
    }
    pa_overlay(Q, ai, lg::pa_ov(C, use, fam, P.det, isAc, detBase, P.art.has_value(), cuv ? &*cuv : nullptr));
    ro_tick(P, ro::rh_fam(P.wstr.value_or("")), detBase, use, isAc, artBase);
    double rate = lg::pa_rate(C, e, speed);
    if (isAc)
        rate = 1.0;
    if (lad)
        rate = std::max(0.01, P.lad.rate);
    std::string ck = std::string("pa:") + e.rel + (isAc ? "#" + P.acTok.value_or("") : std::string());
    uint64_t aa = ai.address();
    if (!Q.clip || ck != *Q.clip || aa != Q.clipAI || (!isAc && !valid(Q.mon)))
    {
        if (aa == Q.clipAI && valid(Q.mon) && x0::is_a(Q.mon, L"AnimMontage"))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", (float)FL("pablendout", 0.25)).o(L"Montage", Q.mon).run();
        Ref mon;
        bool ok = pa_play_anim(ai, q, x0::fs("pupmvslot", "DefaultSlot"),
                               (float)(lad ? FL("paladbi", 0.1) : FL("pablendin", 0.2)), (float)FL("pablendout", 0.25),
                               (float)rate, isAc && !lg::ac_loop(use) ? 1 : 100000, mon);
        Q.clipN++;
        if (!ok && !x0::is_a(q, L"AnimMontage"))
            Q.clipBad++;
        if (Q.clipN <= 30 || Q.clipN % 50 == 0 || Q.clipBad == 5)
        {
            LOG(fmt("body.anim_state ok=%d from=%s to=%s pick=%s fam=%s v=%.0f dir=%s crouch=%s aim=%s fall=%s turn=%s "
                    "face=%s rate=%.2f clip=%s mon=%d disabled=%d",
                    ok ? 1 : 0, ostrs(Q.paLog).c_str(), Q.pa.st->c_str(), pick->st.c_str(), fam.c_str(), speed,
                    sec.c_str(), ostrs(mv.c).c_str(), ostrs(mv.a).c_str(), ostrs(mv.f).c_str(), ostrs(turn).c_str(),
                    Q.pa.face->c_str(), rate, lg::leaf_of(e.rel, '/').c_str(), valid(mon) ? 1 : 0,
                    Q.clipBad == 5 ? 1 : 0));
        }
        Q.clip = ck;
        Q.clipAI = aa;
        Q.mon = mon;
        Q.rate = rate;
        Q.paLog = Q.pa.st;
    }
    else if (std::fabs(rate - Q.rate.value_or(1)) > 0.15)
    {
        Q.rate = rate;
        Call(ai, L"Montage_SetPlayRate").o(L"Montage", Q.mon).f(L"NewPlayRate", (float)rate).run();
    }
}
LnHook &lnh(int v = g_cv)
{
    static std::array<LnHook, x0::kMaxClients> h;
    return h[std::clamp(v, 0, x0::kMaxClients - 1)];
}
std::set<uint64_t> g_lnBad;

bool ln_apply_seh(uint8_t *m, const std::vector<lg::LnStage> &st, const double *ax, double deg, int n)
{
    __try
    {
        int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
        if (ri < 0 || ri > 1)
            return false;
        LnArr *a = reinterpret_cast<LnArr *>(m + 0x598 + ri * 0x10);
        if (!a->p || a->n != n)
            return false;
        lg::ln_apply(a->p, a->n, st, ax, deg);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
void ln_post(uint8_t *m)
{
    const uint64_t ma = (uint64_t)m;
    for (int i = 0; i < x0::kMaxClients; ++i)
    {
        LnHook &h = lnh(i);
        if (h.mesh.load(std::memory_order_relaxed) != ma)
            continue;
        std::unique_lock<std::mutex> g(h.mu, std::try_to_lock);
        if (!g.owns_lock())
        {
            g_lnLkMiss.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (h.mesh.load(std::memory_order_relaxed) != ma || std::fabs(h.deg) < 0.05 || GetTickCount64() - h.at > 500)
            return;
        h.hits++;
        if (ln_apply_seh(m, h.st, h.ax, h.deg, h.n))
            h.done++;
        return;
    }
}
void ln_set(uint64_t mesh, double deg)
{
    LnHook &h = lnh();
    std::lock_guard<std::mutex> g(h.mu);
    if (h.mesh.load(std::memory_order_relaxed) == mesh)
    {
        h.deg = deg;
        h.at = GetTickCount64();
    }
}
bool ln_bind(Body &P, const Ref &mesh)
{
    LnHook &h = lnh();
    uint64_t a = mesh.address();
    {
        std::lock_guard<std::mutex> g(h.mu);
        if (h.mesh.load(std::memory_order_relaxed) == a && !h.st.empty())
            return true;
    }
    if (g_lnBad.count(a))
        return false;
    if (g_lnBad.size() >= 16)
        g_lnBad.clear();
    g_lnBad.insert(a);
    Call cn(mesh, L"GetNumBones");
    int n = cn.run() ? (int)cn.ri() : 0;
    if (n <= 0 || n > 1024)
        return false;
    std::vector<std::string> names(n);
    for (int i = 0; i < n; i++)
    {
        Call c(mesh, L"GetBoneName");
        c.i(L"BoneIndex", i);
        if (c.run())
            names[i] = c.rn();
    }
    std::vector<int> par(n, -1);
    for (int i = 0; i < n; i++)
    {
        if (names[i].empty())
            continue;
        std::wstring wn = W(names[i]);
        Call c(mesh, L"GetParentBone");
        c.n(L"BoneName", wn.c_str());
        std::string pn = c.run() ? c.rn() : std::string();
        if (pn.empty() || pn == "None")
            continue;
        for (int k = 0; k < n; k++)
            if (names[k] == pn)
            {
                par[i] = k;
                break;
            }
    }
    std::vector<lg::LnStage> st = lg::ln_stages(par, names);
    size_t nb = st.empty() ? 0 : st[0].bones.size();
    LOG(fmt("body.lean_skel bones=%d stages=%d stage1_bones=%d", n, (int)st.size(), (int)nb));
    if (st.empty())
        return false;
    g_lnBad.erase(a);
    double ax[3];
    lg::ln_axis(*P.lnBase, ax);
    std::lock_guard<std::mutex> g(h.mu);
    h.mesh.store(a, std::memory_order_relaxed);
    h.n = n;
    h.st = std::move(st);
    h.deg = 0;
    for (int k = 0; k < 3; k++)
        h.ax[k] = ax[k];
    return true;
}
std::mutex g_abm;
std::map<uint64_t, AbSk> g_abSk;
std::map<uint64_t, AbRx> g_abRx;
AbCap g_abCap;
std::atomic<bool> g_abOn{false};
std::atomic<double> g_abYaw{0}, g_abDelay{0.25};
std::set<uint64_t> g_abBadHash;

const AbSk *ab_skel(const Ref &mesh)
{
    uint64_t a = mesh.address();
    auto it = g_abSk.find(a);
    if (it != g_abSk.end() && it->second.n > 0 && valid(it->second.m))
        return it->second.ok ? &it->second : nullptr;
    if (g_abSk.size() > 16)
        g_abSk.clear();
    AbSk &S = g_abSk[a];
    S = AbSk{};
    S.m = mesh;
    Call cn(mesh, L"GetNumBones");
    int n = cn.run() ? (int)cn.ri() : 0;
    if (n <= 0 || n > 1024)
        return nullptr;
    S.n = n;
    ro::Skel k;
    k.names.resize(n);
    k.par.assign(n, -1);
    for (int i = 0; i < n; i++)
    {
        Call c(mesh, L"GetBoneName");
        c.i(L"BoneIndex", i);
        if (c.run())
            k.names[i] = c.rn();
    }
    for (int i = 0; i < n; i++)
    {
        if (k.names[i].empty())
            continue;
        std::wstring wn = W(k.names[i]);
        Call c(mesh, L"GetParentBone");
        c.n(L"BoneName", wn.c_str());
        std::string pn = c.run() ? c.rn() : std::string();
        if (pn.empty() || pn == "None")
            continue;
        k.par[i] = k.idx(pn);
    }
    int hr = ro::hand_r(k);
    int hl = hr >= 0 ? k.idx(ro::mirror(k.names[hr])) : -1;
    if (hr < 0)
    {
        LOG("body.avbones_skel ok=0 why=no_hand_r");
        return nullptr;
    }
    S.names = k.names;
    S.par = k.par;
    S.sel = ab::select(S.names, S.par, hr, hl);
    S.ok = !S.sel.idx.empty();
    LOG(fmt("body.avbones_skel ok=%d mesh=%s bones=%d streamed=%d bytes=%d hash=%08x", S.ok ? 1 : 0, nm(mesh).c_str(),
            n, (int)S.sel.idx.size(), (int)ab::payload_bytes(S.sel), (unsigned)S.sel.hash));
    return S.ok ? &S : nullptr;
}

bool ab_cap_seh(uint8_t *m, ab::Tf *dst, int n)
{
    __try
    {
        int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
        if (ri < 0 || ri > 1)
            return false;
        AbArr *a = reinterpret_cast<AbArr *>(m + 0x598 + ri * 0x10);
        if (!a->p || a->n != n)
            return false;
        std::memcpy(dst, a->p, sizeof(ab::Tf) * (size_t)n);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
bool ab_apply_seh(uint8_t *m, int n, const std::vector<int> &par, const ab::Sel &sel, const ab::Pose &p, double w,
                  double yaw)
{
    __try
    {
        int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
        if (ri < 0 || ri > 1)
            return false;
        AbArr *a = reinterpret_cast<AbArr *>(m + 0x598 + ri * 0x10);
        if (!a->p || a->n != n)
            return false;
        ab::apply(a->p, n, par, sel, p, w, yaw);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
void ab_post(uint8_t *m)
{
    if (!g_abOn.load())
        return;
    uint64_t a = (uint64_t)m;
    std::unique_lock<std::mutex> g(g_abm, std::try_to_lock);
    if (!g.owns_lock())
    {
        g_abLkMiss.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (a == g_abCap.mesh && g_abCap.n > 0)
    {
        if (ab_cap_seh(m, g_abCap.buf.data(), g_abCap.n))
        {
            g_abCap.at = g_abCap.hookAt = x0::now();
            g_abCap.cnt++;
        }
        else
            g_abCap.miss++;
        return;
    }
    auto it = g_abRx.find(a);
    if (it == g_abRx.end())
        return;
    AbRx &R = it->second;
    R.calls++;
    if (R.ring.empty())
        return;
    double now = x0::now();
    double w = ab::weight(now, R.first, R.last);
    if (w <= 0)
        return;
    if (!ab::sample(R.ring, now - g_abDelay.load(), R.tmp))
        return;
    R.hits++;
    if (ab_apply_seh(m, R.n, R.par, R.sel, R.tmp, w, g_abYaw.load()))
        R.done++;
}

uint64_t ab_leader_seh(uint64_t m)
{
    __try
    {
        return *reinterpret_cast<uint64_t *>(m + 0x530);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
void ab_restore(AbCap &cap)
{
    if (!cap.forced)
        return;
    cap.forced = false;
    bool ok = valid(cap.ref) && x0::prop_set<uint8_t>(cap.ref, "VisibilityBasedAnimTickOption", cap.vbt0);
    LOG(fmt("body.avbones_restore ok=%d vbt=%d", ok ? 1 : 0, (int)cap.vbt0));
}

std::string ab_str()
{
    bool on = FL("avbones", 0) == 1;
    g_abOn = on;
    if (!on)
    {
        if (g_abCap.mesh)
        {
            std::lock_guard<std::mutex> g(g_abm);
            ab_restore(g_abCap);
            g_abCap.mesh = 0;
            g_abCap.ref = Ref{};
            g_abSrc = 0;
        }
        return "";
    }
    Ref pawn = local_pawn();
    if (!valid(pawn))
        return "";
    Ref sm = pref(pawn, "ShadowMeshComponent");
    double now = x0::now();
    if (!valid(sm))
    {
        if (!g_abCap.noMesh)
        {
            g_abCap.noMesh = true;
            LOG("body.avbones_src ok=0 why=no_shadow_mesh");
        }
        return "";
    }
    if (!fin_install())
        return "";
    const AbSk *sk = ab_skel(sm);
    if (!sk)
        return "";
    std::string out;
    std::lock_guard<std::mutex> g(g_abm);
    AbCap &cap = g_abCap;
    if (cap.mesh != sm.address() || !valid(cap.ref))
    {
        ab_restore(cap);
        cap.mesh = sm.address();
        cap.ref = sm;
        cap.n = sk->n;
        cap.sel = sk->sel;
        cap.buf.assign((size_t)sk->n, ab::Tf{});
        cap.tmp.assign((size_t)sk->n, ab::Tf{});
        cap.at = cap.hookAt = 0;
        cap.bindAt = now;
        cap.logAt = now - 8;
        cap.cnt = cap.miss = cap.direct = cap.dchg = cap.sent = 0;
        g_abSrcCalls = 0;
        g_abSrc = cap.mesh;
        uint8_t vbt = 255;
        x0::prop<uint8_t>(sm, "VisibilityBasedAnimTickOption", vbt);
        LOG(fmt("body.avbones_bind mesh=%s bones=%d vbt=%d leader=%d", nm(sm).c_str(), sk->n, (int)vbt,
                ab_leader_seh(cap.mesh) ? 1 : 0));
    }
    if (now - cap.hookAt > 1.0 && now - cap.bindAt > 1.0)
    {
        if (FL("avbonesforce", 1) == 1)
        {
            uint8_t vbt = 255;
            if (x0::prop<uint8_t>(sm, "VisibilityBasedAnimTickOption", vbt) && vbt != 0)
            {
                bool ok = x0::prop_set<uint8_t>(sm, "VisibilityBasedAnimTickOption", (uint8_t)0);
                if (!cap.forced)
                    cap.vbt0 = vbt;
                cap.forced = cap.forced || ok;
                LOG(fmt("body.avbones_force_vbt ok=%d from=%d to=0", ok ? 1 : 0, (int)vbt));
            }
        }
        if (ab_cap_seh((uint8_t *)cap.mesh, cap.tmp.data(), cap.n))
        {
            cap.direct++;
            if (std::memcmp(cap.tmp.data(), cap.buf.data(), sizeof(ab::Tf) * (size_t)cap.n) != 0)
            {
                cap.dchg++;
                cap.buf.swap(cap.tmp);
            }
            cap.at = now;
        }
        else
            cap.miss++;
    }
    bool fresh = now - cap.at <= 0.5;
    static uint8_t seq = 0;
    if (fresh)
        out = ab::encode(cap.sel, ++seq, cap.buf.data(), cap.n);
    if (!out.empty())
        cap.sent++;
    if (now - cap.logAt > 10)
    {
        cap.logAt = now;
        LOG(fmt("body.avbones_src_stat10 fresh=%d calls=%llu captures=%llu misses=%llu direct=%llu changed=%llu "
                "sent=%llu bones=%d b64_b=%d forced=%d",
                fresh ? 1 : 0, (unsigned long long)g_abSrcCalls.load(), (unsigned long long)cap.cnt,
                (unsigned long long)cap.miss, (unsigned long long)cap.direct, (unsigned long long)cap.dchg,
                (unsigned long long)cap.sent, (int)cap.sel.idx.size(), (int)out.size(), cap.forced ? 1 : 0));
    }
    return out;
}

void ab_tick(Body &P)
{
    bool on = FL("avbones", 0) == 1;
    if (!on)
    {
        if (g_abOn.exchange(false))
        {
            std::lock_guard<std::mutex> g(g_abm);
            g_abRx.clear();
        }
        return;
    }
    g_abOn = true;
    g_abYaw = FL("avbonesyaw", 0);
    g_abDelay = FL("avbonesdelay", 0.25);
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    uint64_t a = mesh.address();
    auto s = rpart("AB");
    if (!s || s->empty())
        return;
    uint8_t seq;
    int cnt;
    uint32_t h;
    if (!ab::header(*s, seq, cnt, h))
        return;
    {
        std::lock_guard<std::mutex> g(g_abm);
        auto f = g_abRx.find(a);
        if (f != g_abRx.end() && f->second.seq == (int)seq)
            return;
    }
    if (!fin_install())
        return;
    const AbSk *sk = ab_skel(mesh);
    if (!sk)
        return;
    if (sk->sel.hash != h || (int)sk->sel.idx.size() != cnt)
    {
        if (g_abBadHash.insert(a).second)
            LOG(fmt("body.avbones_rx ok=0 why=skel_mismatch mesh=%s local_hash=%08x local_bones=%d rem_hash=%08x "
                    "rem_bones=%d",
                    nm(mesh).c_str(), (unsigned)sk->sel.hash, (int)sk->sel.idx.size(), (unsigned)h, cnt));
        return;
    }
    ab::Pose p;
    if (!ab::decode(*s, sk->sel, p))
        return;
    double now = x0::now();
    std::lock_guard<std::mutex> g(g_abm);
    for (auto it = g_abRx.begin(); it != g_abRx.end();)
    {
        if (it->first != a && now - it->second.last > 30)
            it = g_abRx.erase(it);
        else
            ++it;
    }
    bool fresh = g_abRx.find(a) == g_abRx.end();
    AbRx &R = g_abRx[a];
    if (fresh)
    {
        R.sel = sk->sel;
        R.par = sk->par;
        R.n = sk->n;
        R.logAt = now - 8;
    }
    if (R.seq == (int)seq)
        return;
    R.seq = seq;
    if (R.ring.empty() || now - R.last > 0.5)
    {
        R.ring.clear();
        R.first = now;
        LOG(fmt("body.avbones_rx_start view=%d mesh=%s bones=%d", g_cv, nm(mesh).c_str(), (int)R.sel.idx.size()));
    }
    R.last = now;
    p.at = now;
    R.ring.push_back(std::move(p));
    while (R.ring.size() > 8)
        R.ring.pop_front();
    R.pk++;
    if (now - R.logAt > 10)
    {
        R.logAt = now;
        LOG(fmt("body.avbones_rx_stat10 view=%d packets=%llu calls=%llu sampled=%llu applied=%llu", g_cv,
                (unsigned long long)R.pk, (unsigned long long)R.calls, (unsigned long long)R.hits,
                (unsigned long long)R.done));
    }
}

void pa_lean(Body &P, double now)
{
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    if (!P.lnFor.same(mesh))
    {
        P.lnFor = mesh;
        P.lnBase.reset();
        P.lnCur = 0;
        P.lnSet = 0;
        P.lnAt = 0;
    }
    int mode = (int)FL("palean", 1);
    int want = (!P.wd && (mode == 1 || mode == 2)) ? lg::mv_lean(mv_view(now)) : 0;
    double deg = FL("paleandeg", 15);
    double dt = P.lnAt > 0 ? std::min(0.2, now - P.lnAt) : 0;
    P.lnAt = now;
    if (!P.lnBase)
    {
        if (want == 0)
            return;
        Rot b;
        if (!x0::prop<Rot>(mesh, "RelativeRotation", b))
            return;
        P.lnBase = lg::LRot{b.pitch, b.yaw, b.roll};
    }
    double cur = lg::lean_step(P.lnCur, want * deg, dt, deg * 5);
    P.lnCur = cur;
    if (want != P.lnWant)
    {
        P.lnWant = want;
        P.lnN++;
        if (P.lnN <= 50 || P.lnN % 50 == 0)
            LOG(fmt("body.lean_rx side=%s deg=%.1f base=%.1f,%.1f,%.1f count=%d",
                    want < 0   ? "left"
                    : want > 0 ? "right"
                               : "none",
                    want * deg, P.lnBase->p, P.lnBase->y, P.lnBase->r, P.lnN));
    }
    if (mode == 1)
    {
        if (P.lnSet != 0)
        {
            if (Call(mesh, L"K2_SetRelativeRotation")
                    .r(L"NewRotation", Rot{P.lnBase->p, P.lnBase->y, P.lnBase->r})
                    .b(L"bSweep", false)
                    .b(L"bTeleport", true)
                    .run())
                P.lnSet = 0;
        }
        if (cur != 0 && fin_install())
            ln_bind(P, mesh);
        ln_set(mesh.address(), cur);
        if (want != P.lnLogW)
        {
            P.lnLogW = want;
            LOG(fmt("body.lean_apply deg=%.1f done=%llu hits=%llu", cur, (unsigned long long)lnh().done.load(),
                    (unsigned long long)lnh().hits.load()));
        }
        return;
    }
    ln_set(mesh.address(), 0);
    if (std::fabs(cur - P.lnSet) < 0.05)
        return;
    lg::LRot q = cur == 0 ? *P.lnBase : lg::lean_rot(*P.lnBase, cur);
    if (Call(mesh, L"K2_SetRelativeRotation")
            .r(L"NewRotation", Rot{q.p, q.y, q.r})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run())
        P.lnSet = cur;
}
bool yaw_frame(const Body &P, double now)
{
    return FL("avframe", 0) == 1 && FL("avyawf", 0) > 0 && FL("nsmooth", 0) == 1 && now - P.hbAt <= 0.25;
}

bool g_ovInit = false;
Ref g_holdMo, g_holdAi, g_holdDone;
double g_holdDoneAt = -1e9;
std::unordered_set<std::string> g_unmappedSeen;
bool montage_playing(const Ref &ai, const Ref &mo)
{
    if (!valid(ai) || !valid(mo))
        return false;
    Call c(ai, L"Montage_IsPlaying");
    c.o(L"Montage", mo);
    return c.run() && c.rb();
}
void act_unmapped_note(const std::string &name, const Ref &comp)
{
    if (FL("nlogdebug", 0) == 0 || g_unmappedSeen.size() >= 256 || !g_unmappedSeen.insert(name).second)
        return;
    LOG(x0::LogLevel::Debug, fmt("body.local_act_unmapped montage=%s comp=%s", lf_quote(name).c_str(),
                                 lf_quote(x0::obj_name(comp)).c_str()));
}
void ensure_anim_ov()
{
    if (g_ovInit)
        return;
    g_ovInit = true;
    lg::ov_clear();
    g_unmappedSeen.clear();
    std::string txt;
    if (x0::data("pup_actions.tsv", txt))
        lg::ov_load_actions(txt);
    for (const auto &w : lg::anim_ov().warnings)
        LOG("body.anim_slot_collision " + w);
    if (x0::data("pup_wshot_anim.tsv", txt))
        lg::ov_load_wshot(txt);
    if (x0::data("pup_wreload_anim.tsv", txt))
        lg::ov_load_wreload(txt);
}

void abp_guard()
{
    St &s = S();
    double md = FL("abpguard", 0);
    if (md == 0)
        return;
    Abg &G = s.abg;
    double now = x0::now();
    if (!G.reg)
    {
        G.reg = true;
        LOG("body.abp_init ok=true");
    }
    if (now < G.next)
        return;
    G.next = now + std::max(1.0, FL("abpsec", 2));
    std::string em = emission_str();
    auto addr_view = [&](uint64_t ad, bool &isT) -> int {
        isT = false;
        for (int v = 0; v < x0::kMaxClients; ++v)
        {
            const Pl &p = s.pl[v];
            if (valid(p.pup.pawn) && p.pup.pawn.address() == ad)
                return v;
            if (valid(p.tgt.pawn) && p.tgt.pawn.address() == ad)
            {
                isT = true;
                return v;
            }
        }
        return -1;
    };
    Vec3 lpos;
    bool hasL = local_pos(lpos);
    bool host = x0::is_host();
    bool gateOk = gate_open();
    int n = 0, bad = 0;
    std::vector<std::string> names;
    struct Act
    {
        Ref o;
        std::string tag, name;
        int v;
    };
    std::vector<Act> acts;
    for (const Ref &o : x0::all_of(L"BP_AI_Human_C"))
    {
        bool alive = false;
        if (!valid(o) || !bcall(o, L"IsAlive", alive) || !alive)
            continue;
        n++;
        int64_t h = 0, m = 0;
        bool hm = raw_i64(o, 0xAC8, h) && raw_i64(o, 0xAD0, m);
        Ref mesh = pref(o, "Mesh");
        Ref ai = ocall(mesh, L"GetAnimInstance");
        bool hum = human_class(ai);
        bool noCtl = hm ? (h == 0 && m == 0) : !hum;
        if (!noCtl)
            continue;
        bad++;
        std::string name = nm(o);
        uint64_t ad = o.address();
        bool isT = false;
        int bv = addr_view(ad, isT);
        std::string tag = bv < 0 ? "other" : isT ? "target" : "puppet";
        bool gate = gateOk && !s.pl[bv < 0 ? 0 : bv].far.on;
        names.push_back(name + "/" + tag);
        std::string key = name + "|" + tf(hum);
        if (!G.seen.count(key))
        {
            if (G.nseen > 500)
            {
                G.seen.clear();
                G.nseen = 0;
            }
            G.seen.insert(key);
            G.nseen++;
            double d = -1;
            Vec3 q;
            if (hasL && loc(o, q))
                d = std::sqrt((q.x - lpos.x) * (q.x - lpos.x) + (q.y - lpos.y) * (q.y - lpos.y) +
                              (q.z - lpos.z) * (q.z - lpos.z)) /
                    100;
            bool hb = false;
            std::string hid = x0::prop<bool>(o, "bHidden", hb) ? tf(hb) : "?";
            std::string mode = "?";
            if (valid(mesh))
            {
                Call gm(mesh, L"GetAnimationMode");
                if (gm.run())
                    mode = lg::inum(gm.ri());
            }
            LOG(fmt(
                "body.abp_missing role=%s obj=%s ctl=%s/%s inst=%s human=%s mode=%s hidden=%s dist_cm=%.0f emission=%s",
                tag.c_str(), lf_quote(name).c_str(), hm ? lg::inum(h).c_str() : "nil", hm ? lg::inum(m).c_str() : "nil",
                lf_quote(nm(ai)).c_str(), tf(hum), mode.c_str(), hid.c_str(), d >= 0 ? d * 100.0 : -1.0, em.c_str()));
        }
        if ((tag != "other" && md >= 2 && gate && (tag == "target" || owns_avatar())) ||
            (tag == "other" && md >= 3 && host && gate))
            acts.push_back(Act{o, tag, name, bv});
    }
    if (bad != G.lastBad)
    {
        G.lastBad = bad;
        std::string j;
        for (size_t i = 0; i < names.size() && i < 12; i++)
            j += (i ? "," : "") + names[i];
        LOG(fmt("body.abp_census alive=%d bad=%d emission=%s list=%s", n, bad, em.c_str(),
                j.empty() ? "none" : lf_quote(j).c_str()));
    }
    for (const Act &a : acts)
    {
        const std::string &role = a.tag;
        std::vector<double> q;
        for (double at : G.kill[role])
            if (now - at < 600)
                q.push_back(at);
        G.kill[role] = q;
        bool outro = role == "other";
        double cap = outro ? FL("abpmax3", 6) : FL("abpmax", 4);
        if ((double)q.size() >= cap)
        {
            auto c = G.cap.find(role);
            if (c == G.cap.end() || now - c->second > 600)
            {
                G.cap[role] = now;
                LOG("body.abp_cap role=" + role + " cap=" + (outro ? cap_str("abpmax3", 6) : cap_str("abpmax", 4)) +
                    " win_s=600");
            }
        }
        else
        {
            G.kill[role].push_back(now);
            CvScope cv(a.v < 0 ? g_cv : a.v);
            if (a.v < 0)
                g_inv = false;
            Body &P = s.pl[a.v < 0 ? 0 : a.v].pup;
            Body &T = s.pl[a.v < 0 ? 0 : a.v].tgt;
            if (role == "puppet" && a.o.same(P.pawn))
            {
                pup_flash_clear(P);
                pup_pda_clear(P);
                pup_rev_stop(P, false);
                pup_wounded_iso(P, false);
                pup_mute_bark(P, false);
            }
            else if (role == "target" && a.o.same(T.pawn))
                pup_flash_clear(T);
            hide_actor(a.o, true);
            bool okD = destroy_actor(a.o);
            if (role == "puppet")
            {
                pup_flash_reset(P);
                P.pawn.reset();
                P.path.reset();
                P.state.reset();
                P.uid.reset();
                P.wrlSlot.clear();
                P.wrlMon.reset();
                P.wd = false;
                P.wdOut = false;
                P.wdGod = false;
                P.wdPromptReady = false;
                P.wdHealed = false;
                P.wdBaseHoldSecs = 0.0;
                P.wdHealUntil = 0.0;
                P.whc.reset();
                P.hidden = false;
                P.closeHide = false;
                P.sleepAnim = false;
                P.sleepFail = false;
                P.sleepMon.reset();
                P.tgtNoColl = false;
                P.abpFor.reset();
                P.retryAt = now + 2;
                publish_keep_uids();
                if (!valid(local_pawn()))
                    body_lost();
            }
            else if (role == "target")
            {
                pup_flash_reset(T);
                T.pawn.reset();
                T.path.reset();
                T.uid.reset();
                T.setup = false;
                T.tgtNoColl = false;
                T.retryAt = now + 2;
                publish_keep_uids();
                if (!valid(local_pawn()))
                    body_lost();
            }
            LOG(fmt("body.abp_recycle ok=%s role=%s obj=%s n=%d cap=%d win_s=600", tf(okD), role.c_str(),
                    lf_quote(a.name).c_str(), (int)G.kill[role].size(), (int)cap));
        }
    }
}

void anim_fix()
{
    St &s = S();
    double fx = FL("pupanimfix", 0);
    if (fx != 0 && !s.afOff)
    {
        s.afOff = true;
        LOG("body.animfix_skip why=deprecated val=" + lf_quote(FS("pupanimfix")));
    }
}
lg::AcTx g_acTx;
double g_lastRvAt = -1.0;
double g_fallSince = -1.0;
Ref g_acPawn;
std::vector<Ref> g_acComps;
double g_acCompAt = 0;
int g_acN = 0;
lg::VzRange g_vzLocal;
int g_vzLocalN = 0;
lg::HitSt g_hit;
void hit_poll(const Ref &pawn, double now)
{
    float hp = 0;
    if (x0::is_client() || !fcall(pawn, L"GetHP", hp))
        return;
    double prev = g_hit.hp;
    if (!lg::hit_feed(C, g_hit, hp, now))
        return;
    std::string why;
    auto rel = hit_rel(pawn, why);
    const char *side = rel ? lg::hit_side(*rel) : nullptr;
    g_hitN++;
    bool sent = lg::ac_hit(C, g_acTx, side, now);
    if (g_hitN <= 50 || g_hitN % 50 == 0)
        LOG(fmt("body.local_hit hp_from=%.1f hp_to=%.1f side=%s act=%s %s src=%d n=%d", prev, (double)hp,
                side ? side : "nil", sent ? (*g_acTx.id + lg::inum(g_acTx.seq)).c_str() : "none", why.c_str(),
                (int)FL("pahitsrc", 1), g_hitN));
}
std::string ix_probe()
{
    Ref a = ocall(local_pawn(), L"GetInteractedActor");
    if (!valid(a))
        return std::string();
    bool obj = x0::is_a(a, L"Obj");
    return lg::ix_body(C, x0::obj_name(a), obj, obj ? x0::call_b(a, L"IsAlive", true) : true);
}
std::string ac_poll(const Ref &pawn)
{
    ensure_anim_ov();
    double now = x0::now();
    if (FL("paix", 1) == 1 && s2m_ixtap::install(&ix_probe))
    {
        std::string act;
        if (s2m_ixtap::take(act) && lg::ac_ix(C, g_acTx, act, now))
        {
            g_acN++;
            if (g_acN <= 50 || g_acN % 50 == 0)
                LOG(fmt("body.local_ix act=%s%d obj=%s n=%d stat=%s", g_acTx.id->c_str(), g_acTx.seq,
                        lf_quote(act).c_str(), g_acN, lf_quote(s2m_ixtap::stat()).c_str()));
        }
    }
    if (g_acTx.lhOn)
    {
        bool open = s2m_items::lockMine().has_value() || s2m_items::stashOpen();
        Vec3 lp{};
        bool hasPos = loc(pawn, lp);
        float hp = -1;
        if (!fcall(pawn, L"GetHP", hp))
            hp = -1;
        if (const char *why = lg::lh_tick(C, g_acTx, open, hasPos, lp.x, lp.y, hp, now))
            LOG(fmt("body.local_loot_end why=%s seq=%d dur_s=%.1f seen=%s", why, g_acTx.seq, now - g_acTx.at,
                    tf(g_acTx.lhSeen)));
    }
    if (!g_acPawn.same(pawn) || now >= g_acCompAt)
    {
        g_acComps = comps(pawn, L"/Script/Engine.SkeletalMeshComponent");
        g_acPawn = pawn;
        g_acCompAt = now + 5;
    }
    hit_poll(pawn, now);
    bool v = false;
    if (FL("pavt", 1) == 1 && bcall(pawn, L"IsVaulting", v) && lg::ac_vault(C, g_acTx, v, now))
    {
        g_acN++;
        if (g_acN <= 50 || g_acN % 50 == 0)
            LOG(fmt("body.local_vault act=%s%d n=%d", g_acTx.id->c_str(), g_acTx.seq, g_acN));
    }
    Vec3 vp;
    if (FL("pavt", 1) == 1 && loc(pawn, vp) && lg::vz_track(g_vzLocal, v, vp.z, now) && ++g_vzLocalN <= 50)
        LOG(fmt("body.vaultz_local_end z0_cm=%.0f min_cm=%.0f max_cm=%.0f rise_cm=%.0f dur_s=%.2f", g_vzLocal.z0,
                g_vzLocal.lo, g_vzLocal.hi, g_vzLocal.hi - g_vzLocal.z0, now - g_vzLocal.t0));
    bool pdaOpen = false;
    if (FL("papda", 1) == 1)
    {
        static x0::FastCall fcPda;
        fcPda.call_b(pawn, L"IsUsingPDA", pdaOpen);
    }
    if (const char *pdaWhy = lg::ac_pda_tick(C, g_acTx, pdaOpen, now))
        LOG(fmt("body.local_pda act=%s seq=%d", pdaWhy, g_acTx.seq));
    std::string key, name;
    double rvAt = s2m::damage::revive_start_at();
    bool suppressRevMontage = false;
    if (rvAt > 0 && now - rvAt < 4.1 && FL("revnative", 1) == 1)
    {
        suppressRevMontage = true;
        if (rvAt != g_lastRvAt && now - rvAt < 1.0)
        {
            g_lastRvAt = rvAt;
            if (lg::ac_force(C, g_acTx, "rv", now, 0.5))
            {
                g_acN++;
                if (g_acN <= 50 || g_acN % 50 == 0)
                    LOG(fmt("body.local_act act=rv%d src=revive_native n=%d", g_acTx.seq, g_acN));
            }
        }
    }
    else if (rvAt > 0 && now - rvAt < 1)
    {
        key = "rv" + lg::inum((int64_t)(rvAt * 1000));
        name = "revive";
    }
    if (!suppressRevMontage)
    {
        if (g_acTx.holdOn && !montage_playing(g_holdAi, g_holdMo))
        {
            g_holdDone = g_holdMo;
            g_holdDoneAt = now;
            g_acTx.holdOn = false;
            g_acTx.id.reset();
            g_holdMo.reset();
            g_holdAi.reset();
            LOG(fmt("body.local_act_hold_end why=montage_done seq=%d dur_s=%.1f", g_acTx.seq, now - g_acTx.at));
        }
        std::string hitId;
        Ref hitMo, hitAi;
        bool sup = false;
        for (const Ref &c : g_acComps)
        {
            if (!key.empty() || sup)
                break;
            if (!valid(c))
                continue;
            Ref ai = ocall(c, L"GetAnimInstance");
            if (!valid(ai))
                continue;
            Ref mo = ocall(ai, L"GetCurrentActiveMontage");
            if (!valid(mo))
                continue;
            name = x0::obj_name(mo);
            if (lg::ac_suppressed(name))
            {
                sup = true;
                break;
            }
            auto acid = lg::ac_of(C, name);
            if (!acid)
            {
                act_unmapped_note(name, c);
                continue;
            }
            hitId = *acid;
            hitMo = mo;
            hitAi = ai;
            key = lg::inum((int64_t)mo.address()) + ":" + name;
            break;
        }
        if (sup)
        {
            // The exit montage matched a suppress rule, so drop the hold now instead of
            // waiting for the held montage's blend-out tail.
            if (g_acTx.holdOn)
            {
                g_holdDone = g_holdMo;
                g_holdDoneAt = now;
                g_acTx.holdOn = false;
                g_acTx.id.reset();
                g_holdMo.reset();
                g_holdAi.reset();
                LOG(fmt("body.local_act_hold_end why=suppress montage=%s", lf_quote(name).c_str()));
            }
            key.clear();
            name.clear();
        }
        else if (!key.empty() && lg::ac_is_hold(hitId))
        {
            // A released or suppressed montage lingers in GetCurrentActiveMontage
            // during blend-out. Only a montage that stopped and came back after the release
            // window may replay the hold; the blend-out tail can never re-latch it.
            const bool replay =
                lg::ac_hold_replay(g_holdDone.same(hitMo), montage_playing(hitAi, hitMo), now - g_holdDoneAt, 0.5);
            if (g_holdDone.same(hitMo) && !replay && now - g_holdDoneAt < 2.0)
                key.clear();
            else if (replay || !g_acTx.holdOn || !g_holdMo.same(hitMo))
            {
                g_holdMo = hitMo;
                g_holdAi = hitAi;
                g_holdDone.reset();
                g_acTx.holdOn = true;
                g_acTx.seq = g_acTx.seq % 999 + 1;
                g_acTx.id = hitId;
                g_acTx.at = now;
                g_acN++;
                if (g_acN <= 50 || g_acN % 50 == 0)
                    LOG(fmt("body.local_act_hold act=%s%d src=%s n=%d", hitId.c_str(), g_acTx.seq,
                            lf_quote(name).c_str(), g_acN));
                key.clear();
            }
            else
            {
                g_holdMo = hitMo;
                key.clear();
            }
        }
        if (lg::ac_feed(C, g_acTx, key, name, now))
        {
            g_acTx.holdOn = false;
            g_holdMo.reset();
            g_holdAi.reset();
            g_acN++;
            if (g_acN <= 50 || g_acN % 50 == 0)
                LOG(fmt("body.local_act act=%s%d src=%s n=%d", g_acTx.id->c_str(), g_acTx.seq, lf_quote(name).c_str(),
                        g_acN));
        }
    }
    return lg::ac_token(C, g_acTx, now);
}
int g_lnTx = 0, g_lnN = 0;
bool g_flTx = false;
std::string mv_str()
{
    if (FL("pupmove", 0) <= 0)
    {
        g_fallSince = -1.0;
        return "";
    }
    Ref pawn = local_pawn();
    if (!valid(pawn))
    {
        g_fallSince = -1.0;
        return "";
    }
    Ref cm = pref(pawn, "CharacterMovement");
    static x0::FastCall fcCrouch, fcCmCrouch, fcAim, fcFall, fcJump, fcCmFall, fcLeanL, fcLeanR, fcClimb, fcFlash;
    bool b = false;
    int c = 0, a = 0;
    if (fcCrouch.call_b(pawn, L"IsCrouching", b))
        c = b ? 1 : 0;
    else if (valid(cm) && fcCmCrouch.call_b(cm, L"IsCrouching", b))
        c = b ? 1 : 0;
    if (fcAim.call_b(pawn, L"IsAiming", b))
        a = b ? 1 : 0;
    if (!a && g_hRelax)
        a = 2;
    if (FL("pupanim", 0) == 1)
    {
        int l = (FL("paladder", 1) == 1 && fcClimb.call_b(pawn, L"IsClimbing", b) && b) ? 1 : 0;
        bool falling = false, jumping = false;
        if (fcJump.call_b(pawn, L"IsJumping", b))
            jumping = b;
        if (fcFall.call_b(pawn, L"IsFalling", b))
            falling = b;
        else if (valid(cm) && fcCmFall.call_b(cm, L"IsFalling", b))
            falling = b;
        int f = lg::fall_hold(C, g_fallSince, falling, jumping, l == 1, x0::now());
        // ac_poll reads the pawn (IsVaulting, montages, PDA): only while the body gate is open.
        // m01:: is the read-only gate; detail::body_gate() mutates it.
        std::string at = m01::body_gate() ? ac_poll(pawn) : std::string();
        int ln = 0;
        if (FL("palean", 1) == 1)
        {
            if (fcLeanL.call_b(pawn, L"IsLeaningLeft", b) && b)
                ln = -1;
            else if (fcLeanR.call_b(pawn, L"IsLeaningRight", b) && b)
                ln = 1;
        }
        if (ln != g_lnTx)
        {
            g_lnTx = ln;
            g_lnN++;
            if (g_lnN <= 50 || g_lnN % 50 == 0)
                LOG(fmt("body.local_lean dir=%s n=%d", ln < 0 ? "left" : ln > 0 ? "right" : "none", g_lnN));
        }
        bool fl = false;
        fcFlash.call_b(pawn, L"IsEnabledFlashlight", fl);
        if (fl != g_flTx)
        {
            g_flTx = fl;
            LOG(fmt("body.local_flash on=%d", fl ? 1 : 0));
        }
        int lc = lg::mv_lcode(l == 1, ln, fl);
        if (!at.empty())
            return fmt("#MV:%d,%d,%d,%d,%s", c, a, f, lc, at.c_str());
        if (FL("paladder", 1) == 1 || lc)
            return fmt("#MV:%d,%d,%d,%d", c, a, f, lc);
        return fmt("#MV:%d,%d,%d", c, a, f);
    }
    g_fallSince = -1.0;
    return fmt("#MV:%d,%d", c, a);
}
std::string fh_str()
{
    if (FL("pupfeet", 0) != 1)
        return "";
    Ref cap = pref(local_pawn(), "CapsuleComponent");
    float h = 0;
    static x0::FastCall fcHalfH;
    if (valid(cap) && fcHalfH.call_f(cap, L"GetScaledCapsuleHalfHeight", h) && h > 1)
        return fmt("#FH:%.1f", (double)h);
    return "";
}
} // namespace detail
} // namespace s2m_bodies
