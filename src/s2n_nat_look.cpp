// NPC appearance: part/clothing/face/generator/armor look serialization, the
// mesh and material make/replace path, and the redress entry points.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include "nola_seh.h"
#include "s2n_nat_internal.h"
#include "s2n_hand_logic.h"
#include "s2n_look_logic.h"

namespace s2nat_impl
{

int g_secSet = 0, g_secDif = 0, g_secFail = 0, g_cpdSet = 0, g_cpdDif = 0, g_cpdFail = 0, g_genMiss = 0, g_mutLookH = 0,
    g_genMk = 0, g_genMkMade = 0, g_genMkFail = 0, g_genRemk = 0, g_genMkReuse = 0;
int g_midSet = 0, g_midDif = 0, g_midFail = 0, g_midHost = 0;
auto sec_read_seh(const void *c, uint32_t *m, int cap) -> int
{
    __try
    {
        auto *b = reinterpret_cast<const uint8_t *>(c);
        const uint8_t *d = *reinterpret_cast<const uint8_t *const *>(b + 0x738);
        int n = *reinterpret_cast<const int *>(b + 0x740);
        if (!d || n <= 0)
            return 0;
        if (n > cap)
            n = cap;
        for (int l = 0; l < n; ++l)
        {
            const uint8_t *e = d + (size_t)l * 0x28;
            const uint8_t *h = *reinterpret_cast<const uint8_t *const *>(e);
            int k = *reinterpret_cast<const int *>(e + 8);
            uint32_t v = 0;
            if (h && k > 0)
                for (int i = 0; i < k && i < 32; ++i)
                    if (h[i])
                        v |= 1u << i;
            m[l] = v;
        }
        return n;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto cpd_read_seh(const void *c, float *v, int cap) -> int
{
    __try
    {
        auto *b = reinterpret_cast<const uint8_t *>(c);
        const float *d = *reinterpret_cast<const float *const *>(b + 0x2a8);
        int n = *reinterpret_cast<const int *>(b + 0x2b0);
        if (!d || n <= 0)
            return 0;
        if (n > cap)
            n = cap;
        for (int i = 0; i < n; ++i)
            v[i] = d[i];
        return n;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
int g_scAo = -2, g_scEs = 0, g_scIo = 0, g_scNo = 0, g_scVo = 0;
struct ScRaw
{
    int idx, num;
    float v;
};
auto sc_layout(UObject *m) -> bool
{
    if (g_scAo == -2)
    {
        g_scAo = -1;
        auto *ap = CastField<FArrayProperty>(m->GetPropertyByNameInChain(STR("ScalarParameterValues")));
        auto *sp = ap ? CastField<FStructProperty>(ap->GetInner()) : nullptr;
        FProperty *ip = sp && sp->GetStruct() ? sp->GetStruct()->FindProperty(FName(STR("ParameterInfo"))) : nullptr;
        FProperty *vp = sp && sp->GetStruct() ? sp->GetStruct()->FindProperty(FName(STR("ParameterValue"))) : nullptr;
        auto *isp = CastField<FStructProperty>(ip);
        FProperty *np = isp && isp->GetStruct() ? isp->GetStruct()->FindProperty(FName(STR("Name"))) : nullptr;
        if (np && vp && np->GetSize() == 8 && vp->GetSize() == 4)
        {
            g_scAo = ap->GetOffset_Internal();
            g_scEs = sp->GetSize();
            g_scIo = ip->GetOffset_Internal();
            g_scNo = np->GetOffset_Internal();
            g_scVo = vp->GetOffset_Internal();
        }
    }
    return g_scAo >= 0;
}
auto sc_read_seh(const void *m, ScRaw *out, int cap) -> int
{
    __try
    {
        const uint8_t *base = reinterpret_cast<const uint8_t *>(m) + g_scAo;
        const uint8_t *d = *reinterpret_cast<const uint8_t *const *>(base);
        int n = *reinterpret_cast<const int *>(base + 8);
        if (!d || n <= 0)
            return 0;
        if (n > cap)
            n = cap;
        for (int i = 0; i < n; ++i)
        {
            const uint8_t *el = d + (size_t)i * g_scEs;
            out[i].idx = *reinterpret_cast<const int *>(el + g_scIo + g_scNo);
            out[i].num = *reinterpret_cast<const int *>(el + g_scIo + g_scNo + 4);
            out[i].v = *reinterpret_cast<const float *>(el + g_scVo);
        }
        return n;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
UClass *g_midCls = nullptr;
auto is_mid(UObject *m) -> bool
{
    UClass *k = m ? m->GetClassPrivate() : nullptr;
    if (!k)
        return false;
    if (!g_midCls)
        g_midCls =
            UObjectGlobals::StaticFindObject<UClass *>(nullptr, nullptr, STR("/Script/Engine.MaterialInstanceDynamic"));
    if (g_midCls)
        return k == g_midCls;
    if (k->GetName() == STR("MaterialInstanceDynamic"))
    {
        g_midCls = k;
        return true;
    }
    return false;
}
auto mid_read(UObject *comp, std::vector<s2nlook::Sc> &out, UObject *const *mats = nullptr, int nMats = -1) -> void
{
    static std::unordered_map<uint64_t, std::string> names;
    int n = nMats;
    if (!mats || n < 0)
    {
        Call nmats(comp, STR("GetNumMaterials"));
        n = nmats.run() ? nmats.ri() : 0;
    }
    for (int i = 0; i < n && i < 8; ++i)
    {
        UObject *m = nullptr;
        if (mats && nMats >= 0)
            m = mats[i];
        else
        {
            Call gm(comp, STR("GetMaterial"));
            gm.i(STR("ElementIndex"), i);
            m = gm.run() ? gm.ro() : nullptr;
        }
        if (!is_mid(m) || !sc_layout(m))
            continue;
        ScRaw raw[96];
        int nr = sc_read_seh(m, raw, 96);
        for (int r = 0; r < nr; ++r)
        {
            uint64_t key = ((uint64_t)(uint32_t)raw[r].idx << 32) | (uint32_t)raw[r].num;
            auto it = names.find(key);
            if (it == names.end())
            {
                std::string s;
                bool okName = false;
                try
                {
                    s = w2u(FName(raw[r].idx, raw[r].num).ToString());
                    okName = true;
                }
                catch (...)
                {
                    s.clear();
                }
                if (!okName)
                    continue;
                if (!s2nlook::sc_name_ok(s) || !s2nlook::sc_name_gore(s))
                    s.clear();
                it = names.emplace(key, s).first;
            }
            if (it->second.empty())
                continue;
            s2nlook::Sc e;
            e.slot = i;
            e.name = it->second;
            e.v = raw[r].v;
            out.push_back(std::move(e));
        }
    }
}
auto mid_apply(UObject *comp, const std::vector<s2nlook::Sc> &want) -> int
{
    if (want.empty())
        return 0;
    std::vector<s2nlook::Sc> cur;
    mid_read(comp, cur);
    int set = 0;
    for (const auto &e : want)
    {
        bool same = false;
        for (const auto &c : cur)
            if (c.slot == e.slot && c.name == e.name)
            {
                same = s2nlook::cpd_same(e.v, c.v);
                break;
            }
        if (same)
            continue;
        Call gm(comp, STR("GetMaterial"));
        gm.i(STR("ElementIndex"), e.slot);
        UObject *m = gm.run() ? gm.ro() : nullptr;
        if (m && !is_mid(m))
        {
            Call cm(comp, STR("CreateAndSetMaterialInstanceDynamic"));
            cm.i(STR("ElementIndex"), e.slot);
            m = cm.run() ? cm.ro() : nullptr;
        }
        if (!m)
        {
            ++g_midFail;
            continue;
        }
        std::wstring wn = u2w(e.name);
        Call s(m, STR("SetScalarParameterValue"));
        s.nm(STR("ParameterName"), wn.c_str()).fl(STR("Value"), e.v);
        s.run() ? ++g_midSet : ++g_midFail;
        ++set;
    }
    return set;
}
auto ext_read(UObject *c, Part &p, UObject *const *mats = nullptr, int nMats = -1) -> void
{
    p.ext = true;
    uint32_t hm[8] = {};
    int nl = sec_read_seh(c, hm, 8);
    p.nlod = nl < 0 ? 0 : nl;
    for (int l = 0; l < nl; ++l)
        p.hid.push_back(hm[l]);
    s2nlook::hid_trim(p.hid);
    float cv[16] = {};
    int nc = cpd_read_seh(c, cv, 16);
    for (int i = 0; i < nc; ++i)
        p.cpd.push_back(cv[i]);
    if (C.natmidsc)
        mid_read(c, p.sc, mats, nMats);
}
auto sec_apply(UObject *comp, const std::vector<uint32_t> &want) -> int
{
    uint32_t cur[8] = {};
    int nl = sec_read_seh(comp, cur, 8);
    int set = 0;
    for (int l = 0; l < nl; ++l)
    {
        uint32_t w = l < (int)want.size() ? want[l] : 0u;
        uint32_t d = w ^ cur[l];
        for (int i = 0; i < 32 && d; ++i)
        {
            if (!(d & (1u << i)))
                continue;
            d &= ~(1u << i);
            Call s(comp, STR("ShowMaterialSection"));
            s.i(STR("MaterialID"), i)
                .i(STR("SectionIndex"), -1)
                .bl(STR("bShow"), !(w & (1u << i)))
                .i(STR("LODIndex"), l);
            s.run() ? ++g_secSet : ++g_secFail;
            ++set;
        }
    }
    return set;
}
auto cpd_apply(UObject *comp, const std::vector<float> &want) -> int
{
    float cur[16] = {};
    int n = cpd_read_seh(comp, cur, 16);
    if (n < 0)
        return 0;
    int set = 0;
    for (int i = (int)std::min<size_t>(want.size(), 16) - 1; i >= 0; --i)
    {
        if (i < n && s2nlook::cpd_same(want[i], cur[i]))
            continue;
        Call s(comp, STR("SetCustomPrimitiveDataFloat"));
        s.i(STR("DataIndex"), i).fl(STR("Value"), want[i]);
        s.run() ? ++g_cpdSet : ++g_cpdFail;
        ++set;
    }
    return set;
}
std::unordered_map<UObject *, WRef> g_made;
std::unordered_map<UObject *, std::string> g_madeKey;
std::unordered_map<UObject *, std::vector<std::string>> g_madeEver;
auto pack_path(std::string p) -> std::string
{
    return s2nmab::pack_path(std::move(p));
}
auto unpack_path(const std::string &p0) -> std::string
{
    return s2nmab::unpack_path(p0);
}
auto norm_key(std::wstring n) -> std::string
{
    auto hex = [](wchar_t ch) {
        return (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'F') || (ch >= L'a' && ch <= L'f');
    };
    if (n.size() > 32 && std::all_of(n.end() - 32, n.end(), hex))
        n.resize(n.size() - 32);
    size_t u = n.rfind(L'_');
    if (u != std::wstring::npos && u + 1 < n.size() &&
        std::all_of(n.begin() + (ptrdiff_t)u + 1, n.end(), [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; }))
        n.resize(u);
    return pack_path(w2u(n));
}
auto mat_path(UObject *m) -> std::string
{
    if (!m)
        return "";
    if (is_mid(m))
    {
        m = prop_obj(m, STR("Parent"));
        if (!m)
            return "";
    }
    return pack_path(w2u(m->GetPathName()));
}
int g_wpSet = 0, g_wpFail = 0, g_wpNoCls = 0, g_wpReread = 0;
auto wpn_key(const std::string &k) -> bool
{
    return k.rfind("WeaponInHandsMesh", 0) == 0;
}
auto wpn_split(const std::string &f, std::string &mesh, std::string &cls) -> void
{
    size_t h = f.find('!');
    mesh = f.substr(0, h);
    cls = h == std::string::npos ? std::string() : f.substr(h + 1);
}
auto parts_of(UObject *a, std::vector<Part> &out, bool slots) -> void
{
    std::vector<UObject *> comps;
    comps_of(a, STR("/Script/Engine.SkeletalMeshComponent"), comps);
    std::unordered_map<std::string, int> cnt;
    size_t natives = 0;
    if (g_made.size() > 512)
        for (auto it = g_made.begin(); it != g_made.end();)
        {
            if (!it->second.get())
            {
                g_madeKey.erase(it->first);
                it = g_made.erase(it);
            }
            else
                ++it;
        }
    for (UObject *c : comps)
    {
        if (!c)
            continue;
        std::wstring nm = c->GetName();
        if (nm == STR("ShadowMesh"))
            continue;
        Part p;
        auto mk = g_made.find(c);
        if (mk != g_made.end() && mk->second.get() == c)
        {
            p.key = g_madeKey[c];
            p.made = true;
        }
        else
        {
            if (!s2nlook::part_room(false, natives))
                continue;
            ++natives;
            std::string k = norm_key(nm);
            p.key = k + ":" + std::to_string(cnt[k]++);
        }
        UObject *mesh = c_obj(c, STR("GetSkeletalMeshAsset"));
        if (slots)
        {
            p.self = anim_of(c) != nullptr;
            UObject *src = c;
            if (!p.self)
            {
                UObject *par = c_obj(c, STR("GetAttachParent"));
                if (par && c_obj(par, STR("GetSkeletalMeshAsset")))
                    src = par;
            }
            UObject *sm = src == c ? mesh : c_obj(src, STR("GetSkeletalMeshAsset"));
            p.skel = sm ? prop_obj(sm, STR("Skeleton")) : nullptr;
        }
        p.mesh = mesh ? pack_path(w2u(mesh->GetPathName())) : "";
        if (mesh && wpn_key(p.key))
        {
            UObject *cls = prop_obj(c, STR("AnimClass"));
            if (!cls)
                if (UObject *ai = anim_of(c))
                    cls = ai->GetClassPrivate();
            if (cls)
                p.mesh += "!" + pack_path(w2u(cls->GetPathName()));
        }
        Call nmats(c, STR("GetNumMaterials"));
        int n = nmats.run() ? nmats.ri() : 0;
        UObject *mats[8] = {};
        int nmMats = std::min(n, 8);
        for (int i = 0; i < nmMats; ++i)
        {
            Call gm(c, STR("GetMaterial"));
            gm.i(STR("ElementIndex"), i);
            mats[i] = gm.run() ? gm.ro() : nullptr;
            p.mats.push_back(mats[i] ? mat_path(mats[i]) : "");
        }
        p.vis = c_bool(c, STR("IsVisible"), true);
        p.comp = c;
        if (C.natlooksec)
            ext_read(c, p, mats, nmMats);
        out.push_back(std::move(p));
    }
}
auto look_str(const std::vector<Part> &ps) -> std::string
{
    std::string s;
    for (const auto &p : ps)
    {
        if (!s.empty())
            s += "|";
        s += p.key + "@" + p.mesh + "@";
        for (size_t i = 0; i < p.mats.size(); ++i)
        {
            if (i)
                s += "+";
            s += p.mats[i];
        }
        s += "@" + s2nlook::tail_txt(p.vis, p.ext, p.hid, p.cpd, p.sc);
    }
    return s;
}
auto parse_look(const std::string &s, std::vector<Part> &out) -> void
{
    size_t i = 0;
    while (i <= s.size())
    {
        size_t j = s.find('|', i);
        if (j == std::string::npos)
            j = s.size();
        std::string e = s.substr(i, j - i);
        i = j + 1;
        if (e.empty())
        {
            if (j >= s.size())
                break;
            continue;
        }
        Part p;
        size_t a = e.find('@'), b = a == std::string::npos ? a : e.find('@', a + 1),
               c = b == std::string::npos ? b : e.find('@', b + 1);
        if (c == std::string::npos)
            continue;
        p.key = e.substr(0, a);
        if (p.key.rfind("MeshGen", 0) == 0 || p.key.rfind("Name", 0) == 0)
        {
            if (j >= s.size())
                break;
            continue;
        }
        p.mesh = e.substr(a + 1, b - a - 1);
        std::string ms = e.substr(b + 1, c - b - 1);
        size_t k = 0;
        while (k <= ms.size())
        {
            size_t q = ms.find('+', k);
            if (q == std::string::npos)
                q = ms.size();
            p.mats.push_back(ms.substr(k, q - k));
            k = q + 1;
            if (q >= ms.size())
                break;
        }
        s2nlook::Tail t = s2nlook::tail_parse(e.substr(c + 1));
        p.vis = t.vis;
        p.ext = t.ext;
        p.hid = std::move(t.hid);
        p.cpd = std::move(t.cpd);
        p.sc = std::move(t.sc);
        out.push_back(std::move(p));
        if (j >= s.size())
            break;
    }
}
auto fnv(const std::string &s) -> uint32_t
{
    uint32_t h = 2166136261u;
    for (unsigned char ch : s)
    {
        h ^= ch;
        h *= 16777619u;
    }
    return h ? h : 1;
}

auto special_key(const std::string &k) -> bool
{
    return k.rfind("WeaponInHandsMesh", 0) == 0 || k.rfind("SkeletalMeshComponent", 0) == 0 ||
           k.rfind("CharacterMesh0", 0) == 0;
}
auto body_key(const std::string &k) -> bool
{
    return k.rfind("CharacterMesh0", 0) == 0;
}
nola::StrMap<WRef> g_hostSkel;
auto host_skel(const std::string &mesh) -> UObject *
{
    if (mesh.empty())
        return nullptr;
    auto it = g_hostSkel.find(mesh);
    if (it != g_hostSkel.end())
    {
        if (UObject *sk = it->second.get())
            return sk;
    }
    UObject *ms = find_asset_once(u2w(unpack_path(mesh)));
    UObject *sk = ms ? prop_obj(ms, STR("Skeleton")) : nullptr;
    if (sk)
        g_hostSkel[mesh].set(sk);
    return sk;
}
auto part_pri(const Part &p) -> int
{
    const std::string &m = p.mesh;
    size_t sl = m.rfind('/');
    std::string n = m.substr(sl == std::string::npos ? 0 : sl + 1);
    if (n.rfind("SK_fac_", 0) == 0 || n.rfind("SM_fac_", 0) == 0)
        return 0;
    if (n.rfind("SK_mas_", 0) == 0 || n.rfind("SK_hea_", 0) == 0 || n.rfind("SK_hel_", 0) == 0 ||
        n.rfind("SK_fol_hea", 0) == 0)
        return 1;
    if (n.rfind("SK_han_", 0) == 0 || n.rfind("SK_glo_", 0) == 0)
        return 2;
    return 3;
}
auto face_root(const std::string &m) -> bool
{
    size_t sl = m.rfind('/');
    std::string n = m.substr(sl == std::string::npos ? 0 : sl + 1);
    if (n.rfind("SK_fac_", 0) != 0)
        return false;
    bool digits = true;
    for (size_t i = 7; i < n.size(); ++i)
        if (!(n[i] == '_' || (n[i] >= '0' && n[i] <= '9')))
        {
            digits = false;
            break;
        }
    if (digits)
        return true;
    static std::unordered_map<std::string, bool> memo;
    auto it = memo.find(m);
    if (it != memo.end())
        return it->second;
    bool fac = false;
    if (UObject *sk = host_skel(m))
    {
        try
        {
            fac = w2u(sk->GetName()) == "SKEL_fac";
        }
        catch (...)
        {
            fac = false;
        }
    }
    if (host_skel(m))
        memo[m] = fac;
    return fac;
}
auto compat(UObject *hs, const Part &c) -> bool
{
    return c.made || !hs || !c.skel || hs == c.skel;
}
auto pair_parts(const std::vector<Part> &host, const std::vector<Part> &cl, bool assign, bool natg = false)
    -> std::vector<int>
{
    std::vector<UObject *> hs(host.size(), nullptr);
    for (size_t i = 0; i < host.size(); ++i)
        if (!special_key(host[i].key))
            hs[i] = host_skel(host[i].mesh);
    return s2nlook::pair_parts(
        host, cl, assign, natg, [](const std::string &k) { return special_key(k); },
        [&](size_t i, size_t j) { return compat(hs[i], cl[j]); }, [](const Part &p) { return part_pri(p); });
}

int g_lookNoSpecial = 0;
int g_lookFaceMiss = 0;
auto look_diff(const std::vector<Part> &host, const std::vector<Part> &cl, std::string *why, bool noExtra, bool mut,
               bool natg) -> int
{
    int n = 0;
    auto add = [&](const std::string &t) {
        if (why && why->size() < 300)
            *why += t;
    };
    std::vector<int> m = pair_parts(host, cl, false, natg);
    std::vector<char> used(cl.size(), 0);
    g_lookNoSpecial = 0;
    for (size_t i = 0; i < host.size(); ++i)
    {
        const Part &h = host[i];
        if (m[i] < 0)
        {
            if (!h.vis)
                continue;
            if (special_key(h.key))
            {
                ++g_lookNoSpecial;
                add(" no:" + h.key);
                continue;
            }
            if (face_root(h.mesh))
                ++g_lookFaceMiss;
            ++n;
            add(" miss:" + h.key);
            continue;
        }
        used[m[i]] = 1;
        const Part &c = cl[m[i]];
        bool prop = special_key(h.key) && !body_key(h.key);
        if (wpn_key(h.key))
            continue;
        if (!h.vis && !c.vis)
            continue;
        if (prop && (!h.vis || !c.vis))
            continue;
        if (h.mesh != c.mesh)
        {
            ++n;
            add(" mesh:" + h.key + "=" + c.mesh + "!=" + h.mesh);
            continue;
        }
        if (!mut && h.vis != c.vis)
        {
            ++n;
            add(" vis:" + h.key);
            continue;
        }
        for (size_t k = 0; k < h.mats.size(); ++k)
            if (!h.mats[k].empty() && (k >= c.mats.size() || c.mats[k] != h.mats[k]))
            {
                ++n;
                add(" mat:" + h.key + "/" + std::to_string(k) + "=" +
                    (k < c.mats.size() ? c.mats[k] : std::string("-")) + "!=" + h.mats[k]);
                break;
            }
        if (C.natlooksec && h.ext && c.ext)
        {
            int l = s2nlook::hid_dif(h.hid, c.hid, c.nlod);
            if (l >= 0)
            {
                ++n;
                ++g_secDif;
                add(" sec:" + h.key + "/lod" + std::to_string(l) + "=" + s2nlook::hid_txt(c.hid) +
                    "!=" + s2nlook::hid_txt(h.hid));
            }
            int k = s2nlook::cpd_dif(h.cpd, c.cpd);
            if (k >= 0)
            {
                ++n;
                ++g_cpdDif;
                add(" cpd:" + h.key + "/" + std::to_string(k) + "=" + s2nlook::cpd_txt(c.cpd) +
                    "!=" + s2nlook::cpd_txt(h.cpd));
            }
            if (C.natmidsc)
            {
                g_midHost += (int)h.sc.size();
                int q = s2nlook::sc_dif(h.sc, c.sc);
                if (q >= 0)
                {
                    ++n;
                    ++g_midDif;
                    add(" mid:" + h.key + "/" + std::to_string(h.sc[q].slot) + ":" + h.sc[q].name + "=" +
                        s2nlook::sc_txt(c.sc) + "!=" + s2nlook::sc_txt(h.sc));
                }
            }
        }
    }
    for (size_t j = 0; j < cl.size(); ++j)
        if (!noExtra && !used[j] && cl[j].vis && !special_key(cl[j].key))
        {
            ++n;
            add(" extra:" + cl[j].key);
        }
    return n;
}

int g_lookSet = 0, g_lookFail = 0, g_lookMade = 0, g_lookMakeFail = 0, g_lookFaceMade = 0;
WRef g_smcCls, g_facCls;
int g_faceInit = 0, g_faceRetire = 0, g_faceSkip = 0, g_animLost = 0;
void *g_faceLastCls = nullptr;
int g_faceFm = -1, g_faceCm = -1;

std::unordered_map<void *, SeatFields> g_seatFields;
bool g_seatMissLogged = false;
std::unordered_map<void *, HitDataLayout> g_hitLayouts;
bool g_hitMissLogged = false;

auto clear_refl_caches() -> void
{
    ++g_reflGen;
    g_fn.clear();
    g_fnProps.clear();
    g_clsProps.clear();
    g_boolProps.clear();
    g_off168.clear();
    g_clsOf.clear();
    g_stockOwnedCache.clear();
    g_seatFields.clear();
    g_seatMissLogged = false;
    g_hitLayouts.clear();
    g_hitMissLogged = false;
    g_faceLastCls = nullptr;
    g_faceFm = g_faceCm = -1;
    g_midCls = nullptr;
}

auto seat_fields_of(UObject *ai) -> const SeatFields *
{
    if (!ai)
        return nullptr;
    void *cls = ai->GetClassPrivate();
    if (!cls)
        return nullptr;
    auto it = g_seatFields.find(cls);
    if (it != g_seatFields.end() && it->second.gen == g_reflGen)
        return it->second.ok ? &it->second : nullptr;

    SeatFields sf;
    sf.gen = g_reflGen;
    FProperty *p = class_prop(ai, STR("StateData")).prop;
    FStructProperty *sp = p ? CastField<FStructProperty>(p) : nullptr;
    UScriptStruct *ss = sp ? static_cast<UScriptStruct *>(sp->GetStruct()) : nullptr;
    if (ss)
    {
        const int base = p->GetOffset_Internal();
        const int lim = base + p->GetSize();
        auto resolve_bool = [&](const wchar_t *name, SeatBoolField &dst) {
            FProperty *fp = ss->FindProperty(FName(name));
            if (!fp)
                return;
            const int foff = base + fp->GetOffset_Internal();
            if (is_bool(fp))
            {
                nola::ue::bool_prop_masks(static_cast<FBoolProperty *>(fp), foff, lim, dst.byteOff, dst.readMask,
                                          dst.writeBit);
                dst.valid = dst.readMask != 0 && dst.writeBit != 0;
            }
            else if (fp->GetSize() == 1 && foff >= 0 && foff < lim)
            {
                dst.byteOff = static_cast<uint16_t>(foff);
                dst.readMask = 0xFFu;
                dst.writeBit = 1u;
                dst.valid = true;
            }
        };
        resolve_bool(STR("bIsInContextualAction"), sf.ctx);
        resolve_bool(STR("bShouldDisableLegIK"), sf.noLegIk);
        resolve_bool(STR("bSitting"), sf.sitting);
        sf.ok = sf.sitting.valid || sf.ctx.valid;
    }
    if (!sf.ok && !g_seatMissLogged)
    {
        g_seatMissLogged = true;
        logl("npc.seat_refl ok=0 why=missing_statedata_fields");
    }
    auto [ins, _] = g_seatFields.insert_or_assign(cls, sf);
    return ins->second.ok ? &ins->second : nullptr;
}

__declspec(noinline) auto seat_read_seh(UObject *ai, const SeatFields *sf) -> int
{
    if (!ai || !sf || !sf->ok)
        return -1;
    __try
    {
        const auto *b = reinterpret_cast<const volatile uint8_t *>(ai);
        const bool sit = sf->sitting.valid && ((b[sf->sitting.byteOff] & sf->sitting.readMask) != 0);
        return sit ? 1 : 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}

__declspec(noinline) auto seat_write_seh(UObject *ai, const SeatFields *sf, bool on) -> bool
{
    if (!ai || !sf || !sf->ok)
        return false;
    __try
    {
        auto *b = reinterpret_cast<volatile uint8_t *>(ai);
        auto apply_one = [&](const SeatBoolField &f) {
            if (!f.valid)
                return;
            const uint8_t cur = b[f.byteOff];
            b[f.byteOff] = s2n_cli::seat_rmw_byte(cur, f.readMask, f.writeBit, on);
        };
        apply_one(sf->ctx);
        apply_one(sf->noLegIk);
        apply_one(sf->sitting);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

auto hit_layout_of(UObject *ai) -> const HitDataLayout *
{
    if (!ai)
        return nullptr;
    void *cls = ai->GetClassPrivate();
    if (!cls)
        return nullptr;
    auto it = g_hitLayouts.find(cls);
    if (it != g_hitLayouts.end() && it->second.gen == g_reflGen)
        return it->second.ok ? &it->second : nullptr;

    HitDataLayout hl;
    hl.gen = g_reflGen;
    FProperty *p = class_prop(ai, STR("HitData")).prop;
    FStructProperty *sp = p ? CastField<FStructProperty>(p) : nullptr;
    UScriptStruct *ss = sp ? static_cast<UScriptStruct *>(sp->GetStruct()) : nullptr;
    if (ss)
    {
        const int base = p->GetOffset_Internal();
        const int lim = base + p->GetSize();
        hl.hitBase = base;
        auto find_off = [&](UScriptStruct *st, int stBase, int stLim, const wchar_t *name, int expectSz) -> int {
            FProperty *fp = st ? st->FindProperty(FName(name)) : nullptr;
            if (!fp || fp->GetSize() != expectSz)
                return -1;
            const int off = stBase + fp->GetOffset_Internal();
            return (off >= stBase && off + expectSz <= stLim) ? off : -1;
        };
        hl.partOff = find_off(ss, base, lim, STR("LastHittedBodyPart"), 1);
        hl.dirOff = find_off(ss, base, lim, STR("HitDirection"), 4);
        hl.calcDirOff = find_off(ss, base, lim, STR("CalculatedHitDirection"), 4);
        hl.hasScalars = hl.partOff >= 0 && hl.dirOff >= 0 && hl.calcDirOff >= 0;

        FProperty *hp = ss->FindProperty(FName(STR("Hits")));
        FArrayProperty *ap = hp ? CastField<FArrayProperty>(hp) : nullptr;
        FProperty *inProp = ap ? ap->GetInner() : nullptr;
        FStructProperty *isp = inProp ? CastField<FStructProperty>(inProp) : nullptr;
        UScriptStruct *iss = isp ? static_cast<UScriptStruct *>(isp->GetStruct()) : nullptr;
        if (ap && inProp && iss && ap->GetSize() == 16)
        {
            const int aoff = base + ap->GetOffset_Internal();
            const int stride = inProp->GetSize();
            if (aoff >= base && aoff + 16 <= lim && stride > 0 &&
                static_cast<size_t>(stride) <= s2n_vis::kHitElemMaxStride)
            {
                hl.hitsArrOff = aoff;
                hl.hitStride = static_cast<size_t>(stride);
                hl.elemPartOff = find_off(iss, 0, stride, STR("HitBodyPart"), 1);
                if (hl.elemPartOff < 0)
                    hl.elemPartOff = find_off(iss, 0, stride, STR("BodyPart"), 1);
                hl.elemDirOff = find_off(iss, 0, stride, STR("HitDirection"), 4);
                if (hl.elemDirOff < 0)
                    hl.elemDirOff = find_off(iss, 0, stride, STR("Angle"), 4);
                hl.elemCalcDirOff = find_off(iss, 0, stride, STR("CalculatedHitDirection"), 4);
                if (hl.elemCalcDirOff < 0)
                    hl.elemCalcDirOff = find_off(iss, 0, stride, STR("HitValue"), 4);
                hl.hasHits = hl.elemPartOff >= 0 || hl.elemDirOff >= 0;
            }
        }
        hl.ok = hl.hasScalars;
    }
    if (!hl.ok && !g_hitMissLogged)
    {
        g_hitMissLogged = true;
        logl(x0::LogLevel::Warn, "npc.hit_refl ok=0 why=missing_hitdata_fields");
    }
    auto [ins, _] = g_hitLayouts.insert_or_assign(cls, hl);
    return ins->second.ok ? &ins->second : nullptr;
}

__declspec(noinline) auto hit_read_seh(UObject *ai, const HitDataLayout *hl, int &part, float &dir, float &v) -> bool
{
    if (!ai || !hl || !hl->hasScalars)
        return false;
    __try
    {
        const auto *b = reinterpret_cast<const uint8_t *>(ai);
        part = static_cast<int>(b[hl->partOff]);
        std::memcpy(&dir, b + hl->dirOff, sizeof(float));
        std::memcpy(&v, b + hl->calcDirOff, sizeof(float));
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

__declspec(noinline) auto hit_apply_seh(UObject *ai, const HitDataLayout *hl, uint8_t part, float dir, float v) -> bool
{
    if (!ai || !hl || !hl->hasScalars)
        return false;
    __try
    {
        auto *b = reinterpret_cast<uint8_t *>(ai);
        b[hl->partOff] = part;
        std::memcpy(b + hl->dirOff, &dir, sizeof(float));
        std::memcpy(b + hl->calcDirOff, &v, sizeof(float));
        if (hl->hasHits && hl->hitsArrOff >= 0 && hl->hitStride > 0 && hl->hitStride <= s2n_vis::kHitElemMaxStride)
        {
            uint8_t *arr = b + hl->hitsArrOff;
            uint8_t *data = *reinterpret_cast<uint8_t **>(arr);
            int32_t num = *reinterpret_cast<int32_t *>(arr + 8);
            const int32_t max = *reinterpret_cast<int32_t *>(arr + 12);
            alignas(8) uint8_t elem[s2n_vis::kHitElemMaxStride]{};
            if (hl->elemPartOff >= 0)
                elem[hl->elemPartOff] = part;
            if (hl->elemDirOff >= 0)
                std::memcpy(elem + hl->elemDirOff, &dir, sizeof(float));
            if (hl->elemCalcDirOff >= 0)
                std::memcpy(elem + hl->elemCalcDirOff, &v, sizeof(float));
            const s2n_vis::HitRingResult res = s2n_vis::hit_ring_write(data, num, max, hl->hitStride, elem);
            if (res.ok)
                *reinterpret_cast<int32_t *>(arr + 8) = num;
        }
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

auto proto_sid_of(UObject *o) -> std::string
{
    if (!o || !g_genTab || x0::fi("natpidchk", 1) != 1)
        return {};
    char buf[160];
    const int n = s2n::equip_raw::pawn_proto_sid_ascii_seh(
        reinterpret_cast<uintptr_t>(o), reinterpret_cast<uintptr_t>(g_genTab), buf, sizeof buf, true);
    if (n <= 0)
        return {};
    return std::string(buf, static_cast<size_t>(n));
}
auto face_offs(UObject *ai, int &fm, int &cm) -> bool
{
    void *cls = ai ? ai->GetClassPrivate() : nullptr;
    if (!cls)
        return false;
    if (cls != g_faceLastCls)
    {
        g_faceLastCls = cls;
        g_faceFm = g_faceCm = -1;
        FProperty *p = ai->GetPropertyByNameInChain(STR("FaceData"));
        FStructProperty *sp = p ? CastField<FStructProperty>(p) : nullptr;
        UScriptStruct *ss = sp ? static_cast<UScriptStruct *>(sp->GetStruct()) : nullptr;
        if (ss)
        {
            FProperty *f = ss->FindProperty(FName(STR("FaceMeshComponent")));
            FProperty *c = ss->FindProperty(FName(STR("CharacterSkeletalMeshComponent")));
            if (f && c && f->GetSize() == 8 && c->GetSize() == 8)
            {
                g_faceFm = p->GetOffset_Internal() + f->GetOffset_Internal();
                g_faceCm = p->GetOffset_Internal() + c->GetOffset_Internal();
            }
        }
    }
    fm = g_faceFm;
    cm = g_faceCm;
    return g_faceFm >= 0 && g_faceCm >= 0;
}
auto face_setup(UObject *comp, UObject *body) -> bool
{
    UObject *ai = anim_of(comp);
    if (!ai || !body)
        return false;
    int fm = -1, cm = -1;
    if (!face_offs(ai, fm, cm))
        return false;
    auto **pf = reinterpret_cast<UObject **>(reinterpret_cast<uint8_t *>(ai) + fm);
    auto **pc = reinterpret_cast<UObject **>(reinterpret_cast<uint8_t *>(ai) + cm);
    if (*pf == comp && *pc == body)
        return false;
    *pf = comp;
    *pc = body;
    ++g_faceInit;
    return true;
}
auto is_made(UObject *c) -> bool
{
    auto it = g_made.find(c);
    return c && it != g_made.end() && it->second.get() == c;
}
auto drop_made(UObject *c) -> void
{
    Call d(c, STR("K2_DestroyComponent"));
    d.ob(STR("Object"), c);
    d.run();
    g_made.erase(c);
    g_madeKey.erase(c);
}
auto face_retire(UObject *a) -> int
{
    UObject *nf = c_obj(a, STR("GetAnimatedFaceMeshComponent"));
    if (!nf || is_made(nf))
        return 0;
    std::vector<UObject *> comps;
    comps_of(a, STR("/Script/Engine.SkeletalMeshComponent"), comps);
    std::vector<UObject *> roots;
    for (UObject *c : comps)
        if (c && c != nf && is_made(c) && anim_of(c))
            roots.push_back(c);
    if (roots.empty())
        return 0;
    UObject *body = prop_obj(a, STR("Mesh"));
    for (UObject *r : roots)
    {
        for (UObject *c : comps)
        {
            if (!c || c == r || c_obj(c, STR("GetAttachParent")) != r)
                continue;
            if (is_made(c))
                drop_made(c);
            else if (body)
            {
                Call t(c, STR("K2_AttachToComponent"));
                t.ob(STR("Parent"), body)
                    .i(STR("LocationRule"), 2)
                    .i(STR("RotationRule"), 2)
                    .i(STR("ScaleRule"), 2)
                    .bl(STR("bWeldSimulatedBodies"), false);
                t.run();
            }
        }
        drop_made(r);
        ++g_faceRetire;
    }
    return (int)roots.size();
}
std::unordered_map<void *, std::string> g_animSt;
auto anim_state(UObject *a) -> std::string
{
    std::string s;
    UObject *m = prop_obj(a, STR("Mesh"));
    s += m ? (anim_of(m) ? "body:ok" : (prop_obj(m, STR("AnimClass")) ? "body:NO_INST" : "body:NO_CLASS"))
           : "body:no_mesh";
    UObject *w = c_obj(a, STR("GetWeaponInHandsMeshComponent"));
    UObject *wm = w ? c_obj(w, STR("GetSkeletalMeshAsset")) : nullptr;
    if (wm)
        s += anim_of(w) ? ",wpn:ok" : (prop_obj(w, STR("AnimClass")) ? ",wpn:NO_INST" : ",wpn:NO_CLASS");
    else
        s += ",wpn:none";
    return s;
}
auto anim_watch(UObject *a, const char *who) -> void
{
    if (!a)
        return;
    std::string st = anim_state(a);
    auto &old = g_animSt[a];
    if (old == st)
        return;
    if (old.find("NO_") != std::string::npos || st.find("NO_") != std::string::npos)
    {
        char b[300];
        snprintf(b, sizeof b, "npc.anim_watch who=%s actor=%s from=%s to=%s", who, lf_q(w2u(a->GetName())).c_str(),
                 old.empty() ? "none" : old.c_str(), st.c_str());
        logl(b);
        if (st.find("NO_") != std::string::npos)
            ++g_animLost;
    }
    old = st;
    if (g_animSt.size() > 512)
        g_animSt.clear();
}
auto make_part(UObject *a, UObject *src, bool faceRoot) -> UObject *
{
    UObject *cls = g_smcCls.get();
    if (!cls)
    {
        cls =
            UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, STR("/Script/Engine.SkeletalMeshComponent"));
        g_smcCls.set(cls);
    }
    if (!cls || !a || !src)
        return nullptr;
    UObject *comp = nullptr;
    {
        Call c(a, STR("AddComponentByClass"));
        c.ob(STR("Class"), cls).bl(STR("bManualAttachment"), true).bl(STR("bDeferredFinish"), false);
        if (uint8_t *t = c.at(STR("RelativeTransform"), 0x60))
        {
            auto *q = reinterpret_cast<double *>(t);
            q[3] = 1.0;
            q[8] = 1.0;
            q[9] = 1.0;
            q[10] = 1.0;
        }
        if (c.run())
            comp = c.ro();
    }
    if (!comp)
        return nullptr;
    {
        Call c(comp, STR("K2_AttachToComponent"));
        c.ob(STR("Parent"), src)
            .i(STR("LocationRule"), 2)
            .i(STR("RotationRule"), 2)
            .i(STR("ScaleRule"), 2)
            .bl(STR("bWeldSimulatedBodies"), false);
        c.run();
    }
    if (faceRoot)
    {
        UObject *fc = g_facCls.get();
        if (!fc)
        {
            fc = UObjectGlobals::StaticFindObject<UObject *>(
                nullptr, nullptr, STR("/Game/_STALKER2/Animations/Fac/AnimBP_Fac.AnimBP_Fac_C"));
            g_facCls.set(fc);
        }
        if (fc)
        {
            Call c(comp, STR("SetAnimInstanceClass"));
            c.ob(STR("NewClass"), fc);
            c.run();
            face_setup(comp, src);
        }
        else
            faceRoot = false;
    }
    if (!faceRoot)
    {
        Call c(comp, STR("SetLeaderPoseComponent"));
        c.ob(STR("NewLeaderBoneComponent"), src)
            .bl(STR("bForceUpdate"), true)
            .bl(STR("bInFollowerShouldTickPose"), false);
        c.run();
    }
    return comp;
}
GenSidFn g_genSid = nullptr;
GenResizeFn g_genResize = nullptr;
GenRedressFn g_genRedress = nullptr;
uint8_t *g_genTab = nullptr;
uint64_t g_genTramp = 0;
PLH::x64Detour *g_genDet = nullptr;
const char *g_genState = "not_installed";
uintptr_t g_genPend = 0;
uint32_t g_genIds[48] = {};
int g_genN = 0;
uintptr_t g_genArmorPend = 0;
bool g_genArmorActive = false;
std::string g_genArmorSid, g_genArmorHelmet, g_genArmorPicks;
int g_genRe = 0, g_genOk = 0, g_genFail = 0, g_genHook = 0, g_genDrop = 0, g_genSent = 0, g_genMre = 0;
int g_handDrop = 0;
double g_genMsMax = 0;
auto gen_of(void *a) -> uintptr_t
{
    __try
    {
        uintptr_t ob = *reinterpret_cast<uintptr_t *>(reinterpret_cast<uint8_t *>(a) + 0x650);
        return ob ? *reinterpret_cast<uintptr_t *>(ob + 0x690) : 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto gen_read(uintptr_t gen, uint32_t *s118, uint32_t *ids, int cap) -> int
{
    __try
    {
        *s118 = *reinterpret_cast<uint32_t *>(gen + 0x118);
        int n = *reinterpret_cast<int *>(gen + 0x20);
        auto *d = *reinterpret_cast<uint32_t **>(gen + 0x18);
        if (!d || n < 0 || n > cap)
            return n > cap ? -1 : 0;
        for (int i = 0; i < n; ++i)
            ids[i] = d[i];
        return n;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto gen_cstr(uint32_t id, char *b, int n) -> void
{
    if (!b || n <= 0)
        return;
    b[0] = 0;
    if (static_cast<int32_t>(id) <= 0 || !g_genTab)
    {
        strcpy_s(b, n, "-");
        return;
    }
    wchar_t wbuf[200];
    int slen = s2n::equip_raw::sid_read_wide_seh(reinterpret_cast<uintptr_t>(g_genTab), static_cast<int32_t>(id), wbuf,
                                                 200, false);
    if (slen <= 0)
    {
        strcpy_s(b, n, "-");
        return;
    }
    int k = 0;
    for (int i = 0; i < slen && k < n - 1; ++i)
    {
        wchar_t c = wbuf[i];
        b[k++] = (c < 128 && c != '/' && c != '|' && c != '@' && c != '+' && c != ';' && c != '#') ? (char)c : '_';
    }
    b[k] = 0;
}
auto gen_picks(uintptr_t gen, std::string *sid) -> std::string
{
    uint32_t s118 = 0, ids[48];
    int n = gen ? gen_read(gen, &s118, ids, 48) : -1;
    if (n <= 0)
        return "";
    char b[256];
    if (sid)
    {
        gen_cstr(s118, b, sizeof b);
        *sid = b;
    }
    std::string o;
    for (int i = 0; i < n; ++i)
    {
        gen_cstr(ids[i], b, sizeof b);
        if (i)
            o += "/";
        o += b;
    }
    return o;
}
auto gen_str(void *a) -> std::string
{
    std::string sid;
    std::string p = gen_picks(gen_of(a), &sid);
    if (p.empty() || sid.empty() || sid == "-")
        return "";
    return sid + "/" + p;
}
auto look_gen(const std::string &look) -> std::string
{
    size_t k = look.find("MeshGen:0@");
    if (k == std::string::npos || (k > 0 && look[k - 1] != '|'))
        return "";
    size_t a = k + 10, b = look.find('@', a);
    return b == std::string::npos ? "" : look.substr(a, b - a);
}
auto look_name(const std::string &look) -> std::string
{
    size_t k = look.find("Name:0@");
    if (k == std::string::npos || (k > 0 && look[k - 1] != '|'))
        return "";
    size_t a = k + 7, b = look.find('@', a);
    if (b == std::string::npos || b <= a)
        return "";
    return s2nmc::decode_nl_name(std::string_view(look).substr(a, b - a));
}
using NpcDispNameFn = FString *(*)(void *, FString *, const FString *);
auto npc_model_ptr_seh(UObject *o) -> void *
{
    if (!o)
        return nullptr;
    __try
    {
        auto *ent = *reinterpret_cast<uint8_t **>(reinterpret_cast<uint8_t *>(o) + s2n::off::kObjData);
        if (reinterpret_cast<uintptr_t>(ent) < s2n::off::kMinValidPtr)
            return nullptr;
        void *nm = *reinterpret_cast<void **>(ent + 0x688);
        return reinterpret_cast<uintptr_t>(nm) >= s2n::off::kMinValidPtr ? nm : nullptr;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return nullptr;
    }
}
auto npc_disp_call_seh(NpcDispNameFn fn, void *npcModel, FString *out, const FString *key) -> bool
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        fn(npcModel, out, key);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return false;
    }
}
auto npc_disp_name(UObject *o) -> std::string
{
    static bool s_chk = false;
    static NpcDispNameFn s_fn = nullptr;
    if (!s_chk)
    {
        s_chk = true;
        auto *base = reinterpret_cast<const uint8_t *>(base_module());
        static constexpr uintptr_t kFnNpcDispName = 0xA9DDEC;
        static const uint8_t kNpcDispPro[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57,
                                                0x55, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00};
        if (base && mem_eq_seh(base + kFnNpcDispName, kNpcDispPro, sizeof kNpcDispPro))
            s_fn = reinterpret_cast<NpcDispNameFn>(const_cast<uint8_t *>(base + kFnNpcDispName));
    }
    if (!s_fn || !o)
        return "";
    void *npcModel = npc_model_ptr_seh(o);
    if (!npcModel)
        return "";
    FString emptyFb(L"");
    FString outFs;
    if (!npc_disp_call_seh(s_fn, npcModel, &outFs, &emptyFb))
        return "";
    const wchar_t *wp = *outFs;
    if (!wp || !*wp)
        return "";
    std::string u8 = w2u(wp);
    if (u8.empty() || u8.size() > 128)
        return "";
    return u8;
}
auto gen_write_ids_seh(uintptr_t gen, const uint32_t *ids, int n) -> bool
{
    if (!gen || !ids || n <= 0 || n > 48)
        return false;
    __try
    {
        if (*reinterpret_cast<int *>(gen + 0x24) < n)
            g_genResize(gen + 0x18, n);
        auto *d = *reinterpret_cast<uint32_t **>(gen + 0x18);
        if (!d || *reinterpret_cast<int *>(gen + 0x24) < n)
            return false;
        for (int i = 0; i < n; ++i)
            d[i] = ids[i];
        *reinterpret_cast<int *>(gen + 0x20) = n;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto gen_closed_suit_face(const std::string &suitGen) -> const char *
{
    if (suitGen == "DOL_06_a_MeshGenerator" || suitGen == "STA_04_a_MeshGenerator" ||
        suitGen == "SVO_06_a_MeshGenerator")
        return "Fac_20_00_with_Hea_sta_04_a_with_Mas_sta_04_fac_20_00_with_Bpa_sta_04_a";
    if (suitGen == "ISK_18_a_MeshGenerator" || suitGen == "SCI_18_a_MeshGenerator")
        return "Fac_20_01_with_Mas_sci_18_a_fac_20_01";
    if (suitGen == "ISK_19_a_MeshGenerator" || suitGen == "SCI_19_a_MeshGenerator")
        return "Fac_20_00_with_Hea_sci_19_a_with_Mas_sta_04_fac_20_00";
    return "";
}
auto gen_armor_canonicalize(uintptr_t gen) -> void
{
    uint32_t s118 = 0, rolledIds[48] = {};
    int rn = gen_read(gen, &s118, rolledIds, 48);
    if (rn <= 0)
        return;

    // A pick list from the owner of the body is applied as sent; picks this table does not know are
    // skipped. The table-driven rules below only run when there is no list or none of it resolves.
    if (!g_genArmorPicks.empty())
    {
        uint32_t listIds[48] = {};
        int listN = 0;
        size_t i = 0;
        while (i <= g_genArmorPicks.size() && listN < 48)
        {
            size_t j = g_genArmorPicks.find('/', i);
            if (j == std::string::npos)
                j = g_genArmorPicks.size();
            const std::string t = g_genArmorPicks.substr(i, j - i);
            i = j + 1;
            if (t.empty())
                continue;
            const uint32_t id = g_genSid(g_genTab, u2w(t).c_str(), 1);
            if (id != 0)
                listIds[listN++] = id;
        }
        if (listN > 0)
        {
            if (gen_write_ids_seh(gen, listIds, listN))
                ++g_genHook;
            return;
        }
    }

    std::string bodyArmor, cloPick, torPick, legPick, handPick;
    char buf[256];
    for (int i = 0; i < rn; ++i)
    {
        gen_cstr(rolledIds[i], buf, sizeof buf);
        std::string p(buf);
        if (p.empty() || p == "-" || p == "Empty")
            continue;
        if (bodyArmor.empty() && p.rfind("Ful_", 0) == 0)
            bodyArmor = std::move(p);
        else if (cloPick.empty() && p.rfind("Clo_", 0) == 0)
            cloPick = std::move(p);
        else if (torPick.empty() && p.rfind("Tor_", 0) == 0)
            torPick = std::move(p);
        else if (legPick.empty() && p.rfind("Leg_", 0) == 0)
            legPick = std::move(p);
        else if (handPick.empty() && (p.rfind("Glo_", 0) == 0 || p.rfind("Han_", 0) == 0))
            handPick = std::move(p);
    }
    // Unique story-NPC generators without a Ful_* BodyArmor slot keep their rolled picks intact.
    if (bodyArmor.empty())
        return;

    std::vector<std::string> canon;
    canon.reserve(7);
    canon.push_back(bodyArmor);

    const char *closedFace = gen_closed_suit_face(g_genArmorSid);
    if (closedFace[0] != '\0')
    {
        canon.push_back(closedFace);
    }
    else if (g_genArmorSid == "SCI_17_a_MeshGenerator" && g_genArmorHelmet.empty())
    {
        canon.push_back("Fac_30_03_with_Mas_sci_17_a_fac_30_03_Hea_sci_17_a");
    }
    else if (!g_genArmorHelmet.empty() && g_genArmorHelmet.rfind("Fac_", 0) == 0)
    {
        canon.push_back(g_genArmorHelmet);
    }
    else
    {
        canon.push_back("Fac_30_04");
        if (!g_genArmorHelmet.empty())
            canon.push_back(g_genArmorHelmet);
    }

    if (!cloPick.empty())
    {
        if (g_genArmorSid == "STA_02_a_MeshGenerator")
            canon.push_back("Clo_sta_02_b");
        else if (g_genArmorSid == "BAN_03_a_MeshGenerator")
            canon.push_back("Clo_ban_03_a");
        else
            canon.push_back(cloPick);
    }
    if (!torPick.empty())
    {
        if (g_genArmorSid == "BAN_01_a_MeshGenerator")
            canon.push_back("Tor_ban_01_a");
        else if (g_genArmorSid == "BAN_10_a_MeshGenerator")
            canon.push_back("Tor_ban_01_a_ban_10");
        else
            canon.push_back(torPick);
    }
    if (!legPick.empty())
    {
        if (legPick.rfind("Leg_dol_01_", 0) == 0)
            canon.push_back("Leg_dol_01_a");
        else
            canon.push_back(legPick);
    }
    uint32_t outIds[48] = {};
    int outN = 0;
    for (const std::string &s : canon)
    {
        if (outN >= 48)
            break;
        uint32_t id = g_genSid(g_genTab, u2w(s).c_str(), 1);
        if (id != 0)
            outIds[outN++] = id;
    }
    // The hand slot is resolved separately because a canonical glove SID is not
    // guaranteed to exist in this generator's table. Dropping to no hand entry
    // renders the NPC handless, so keep the rolled pick as the fallback.
    if (!handPick.empty() && outN < 48)
    {
        auto lookup = [](const std::string &sid) -> uint32_t { return g_genSid(g_genTab, u2w(sid).c_str(), 1); };
        const uint32_t id = s2nhand::resolve(handPick, lookup);
        if (id != 0)
            outIds[outN++] = id;
        else if (C.natlog && g_handDrop < 8)
        {
            ++g_handDrop;
            logl("hand_drop gen=" + lf_q(g_genArmorSid) + " roll=" + lf_q(handPick));
        }
    }
    if (outN > 0 && gen_write_ids_seh(gen, outIds, outN))
        ++g_genHook;
}
auto gen_redress_seh(void *a, uint32_t *sid) -> bool
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        g_genRedress(a, sid);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return false;
    }
}
auto gen_on() -> bool
{
    return C.natgen && g_genDet && g_genTramp;
}
// Why the last gen_apply did not leave the copy on the host's generator look.
s2nlg::Miss g_genApplyMiss = s2nlg::Miss::none;
auto gen_apply(UObject *a, const std::string &g) -> int
{
    g_genApplyMiss = s2nlg::Miss::none;
    if (!gen_on())
    {
        g_genApplyMiss = s2nlg::Miss::gen_off;
        return -1;
    }
    if (!a || g.find('/') == std::string::npos)
    {
        g_genApplyMiss = s2nlg::Miss::bad_look;
        return -1;
    }
    uintptr_t gen = gen_of(a);
    if (!gen)
    {
        g_genApplyMiss = s2nlg::Miss::no_gen_obj;
        return -1;
    }
    auto drop = [&]() {
        std::vector<UObject *> comps;
        comps_of(a, STR("/Script/Engine.SkeletalMeshComponent"), comps);
        for (UObject *c : comps)
            if (is_made(c))
            {
                drop_made(c);
                ++g_genDrop;
            }
    };
    auto redress = [&](const std::string &sid, const std::string &want) -> bool {
        uint32_t ids[48];
        int n = 0;
        size_t i = 0;
        while (i <= want.size() && n < 48)
        {
            size_t j = want.find('/', i);
            if (j == std::string::npos)
                j = want.size();
            std::string t = want.substr(i, j - i);
            ids[n++] = (t.empty() || t == "-") ? 0u : g_genSid(g_genTab, u2w(t).c_str(), 1);
            i = j + 1;
            if (j >= want.size())
                break;
        }
        uint32_t sidId = g_genSid(g_genTab, u2w(sid).c_str(), 1);
        std::memcpy(g_genIds, ids, sizeof(uint32_t) * n);
        g_genN = n;
        g_genPend = gen;
        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        bool ran = gen_redress_seh(a, &sidId);
        QueryPerformanceCounter(&t1);
        g_genPend = 0;
        g_genN = 0;
        double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
        if (ms > g_genMsMax)
            g_genMsMax = ms;
        ++g_genRe;
        bool ok = ran && gen_picks(gen_of(a), nullptr) == want;
        ok ? ++g_genOk : ++g_genFail;
        return ok;
    };
    const int r = s2nlook::gen_apply_plan(g, gen_picks(gen, nullptr), drop, redress);
    if (r < 0)
        g_genApplyMiss = s2nlg::Miss::redress_failed;
    return r;
}
auto gen_same(UObject *a, const std::string &g) -> bool
{
    size_t sl = g.find('/');
    return sl != std::string::npos && gen_picks(gen_of(a), nullptr) == g.substr(sl + 1);
}
auto gen_keep(std::vector<Part> &host, const std::vector<Part> &cl, std::string *why, bool count) -> int
{
    int miss = 0;
    bool mk = C.natgenmk && C.natlooksec;
    host.erase(std::remove_if(host.begin(), host.end(),
                              [&](const Part &p) {
                                  int first = -1;
                                  for (const Part &c : cl)
                                      if (c.comp && (mk || !c.made) && !c.mesh.empty() && c.mesh == p.mesh)
                                      {
                                          first = c.made ? 1 : 0;
                                          break;
                                      }
                                  // gen_host counts the parts that still had to be made, so that
                                  // gen_made can be held against it; parts a previous pass made are
                                  // counted apart.
                                  switch (s2nlg::host_part_need(special_key(p.key) && !body_key(p.key), first, p.vis,
                                                                !p.mesh.empty(), mk))
                                  {
                                  case s2nlg::Need::keep:
                                  case s2nlg::Need::native:
                                      return false;
                                  case s2nlg::Need::reuse:
                                      if (count)
                                          ++g_genMkReuse;
                                      return false;
                                  case s2nlg::Need::make:
                                      if (count)
                                          ++g_genMk;
                                      return false;
                                  case s2nlg::Need::lost:
                                      ++miss;
                                      if (why && why->size() < 300)
                                          *why += " gerador_falta:" + p.key;
                                      return true;
                                  default:
                                      return true;
                                  }
                              }),
               host.end());
    if (!C.natlooksec)
        return 0;
    g_genMiss += miss;
    return miss;
}
// Whether a miss may keep this copy's look open for another pass. A copy that has missed the same host
// look `kMissRetryMax` times in a row stops being retried; `gaveUp` is set once, on that pass.
s2nlg::MissBook g_missBudget;
auto look_miss_budget(UObject *a, const std::string &gs, s2nlg::Miss m, bool &gaveUp) -> bool
{
    return g_missBudget.open(reinterpret_cast<uintptr_t>(a), gs, m, gaveUp);
}
// True once this copy has given up on the generator look `gs`: it is neither redressed nor counted as
// a mismatch again until the host sends a different look.
auto look_gave_up(UObject *a, const std::string &gs) -> bool
{
    return g_missBudget.gave_up(reinterpret_cast<uintptr_t>(a), gs);
}
// One `npc.look_miss` line per copy when the host's generator look is not on it, again when the
// reason changes, and once more when the retries run out.
std::unordered_map<uintptr_t, std::string> g_missLast;
// A released copy goes back to the pool and its address is reused: it starts with a fresh budget.
auto look_budget_forget(UObject *a) -> void
{
    const uintptr_t key = reinterpret_cast<uintptr_t>(a);
    g_missBudget.forget(key);
    g_missLast.erase(key);
}
auto look_miss_note(UObject *a, const std::string &gs, s2nlg::Miss m, int unmade, bool gaveUp) -> void
{
    const uintptr_t key = reinterpret_cast<uintptr_t>(a);
    if (g_missLast.size() > 256)
        g_missLast.clear();
    const bool isNew = s2nlg::miss_is_new(g_missLast[key], m);
    if (m == s2nlg::Miss::none)
        g_missLast.erase(key);
    if (!isNew && !gaveUp)
        return;
    int uid = 0;
    std::string sid = "-";
    for (const auto &[k, e] : K.E)
        if (e.body.get() == a)
        {
            uid = e.h.uid;
            sid = e.h.sid.empty() ? std::string("-") : e.h.sid;
            break;
        }
    const size_t sl = gs.find('/');
    logl("npc.look_miss uid=" + std::to_string(uid) + " sid=" + lf_q(sid) +
         " gen=" + lf_q(sl == std::string::npos ? gs : gs.substr(0, sl)) + " why=" + s2nlg::miss_name(m) +
         " unmade=" + std::to_string(unmade) + " gave_up=" + (gaveUp ? "1" : "0"));
}
auto apply_look(UObject *a, const std::string &look, int &mism, std::string *why, bool mut) -> void
{
    std::vector<Part> host, cl;
    parse_look(look, host);
    std::string gs = gen_on() && !mut ? look_gen(look) : std::string();
    const bool gaveUpBefore = !gs.empty() && look_gave_up(a, gs);
    bool natg = !gs.empty() && !gaveUpBefore && gen_apply(a, gs) >= 0;
    if (gaveUpBefore)
        g_genApplyMiss = s2nlg::Miss::redress_failed;
    if (!mut)
        face_retire(a);
    UObject *ownFace = mut ? nullptr : c_obj(a, STR("GetAnimatedFaceMeshComponent"));
    parts_of(a, cl, true);
    bool genMk = natg && C.natgenmk && C.natlooksec;
    if (natg)
        for (size_t j = 0; j < cl.size();)
        {
            if (cl[j].made && cl[j].comp && (!genMk || s2nlook::made_stale(cl[j].key, cl[j].mesh, host, cl)))
            {
                drop_made(cl[j].comp);
                ++g_genDrop;
                cl.erase(cl.begin() + (ptrdiff_t)j);
            }
            else
                ++j;
        }
    std::string gmw;
    int gmiss = natg ? gen_keep(host, cl, C.natlooksec ? &gmw : nullptr, true) : 0;
    std::vector<int> m = pair_parts(host, cl, !mut, genMk);
    s2nlg::Make mkc;
    {
        std::vector<size_t> ord;
        for (size_t i = 0; i < host.size(); ++i)
            if ((!natg || genMk) && !mut && m[i] < 0 && !special_key(host[i].key) && !host[i].mesh.empty() &&
                host[i].vis)
                ord.push_back(i);
        std::stable_sort(ord.begin(), ord.end(), [&](size_t x, size_t y) {
            return (face_root(host[x].mesh) ? 0 : 1) < (face_root(host[y].mesh) ? 0 : 1);
        });
        int made = 0;
        const int mkCap = genMk ? C.natgenmkmax : C.natmkmax;
        mkc.need = (int)ord.size();
        for (size_t oi = 0; oi < ord.size(); ++oi)
        {
            const size_t i = ord[oi];
            const s2nlg::Stop stop = s2nlg::make_stop(made, mkCap, s2nlook::make_room(cl.size()));
            if (stop != s2nlg::Stop::go)
            {
                const int left = (int)(ord.size() - oi);
                (stop == s2nlg::Stop::capped ? mkc.capped : mkc.noroom) += left;
                break;
            }
            UObject *hs = host_skel(host[i].mesh);
            UObject *body = nullptr;
            UObject *src = nullptr;
            for (const Part &c : cl)
            {
                if (!c.comp)
                    continue;
                if (body_key(c.key) && !body)
                    body = c.comp;
                if (c.self && hs && c.skel == hs && !src)
                    src = c.comp;
            }
            bool fr = false;
            if (!src)
            {
                if (face_root(host[i].mesh) && body && ownFace)
                {
                    ++g_faceSkip;
                    ++mkc.own_face;
                    continue;
                }
                if (face_root(host[i].mesh) && body)
                {
                    src = body;
                    fr = true;
                }
                else
                    src = body;
            }
            UObject *comp = make_part(a, src, fr);
            if (!comp)
            {
                ++g_lookMakeFail;
                ++mkc.failed;
                if (genMk)
                    ++g_genMkFail;
                continue;
            }
            ++made;
            ++mkc.made;
            ++g_lookMade;
            if (fr)
                ++g_lookFaceMade;
            if (genMk)
                ++g_genMkMade;
            if (genMk)
            {
                if (g_madeEver.size() > 512)
                    g_madeEver.clear();
                std::vector<std::string> &ev = g_madeEver[a];
                if (std::find(ev.begin(), ev.end(), host[i].key) != ev.end())
                    ++g_genRemk;
                else
                    ev.push_back(host[i].key);
            }
            g_made[comp].set(comp);
            g_madeKey[comp] = host[i].key;
            Part p;
            p.key = host[i].key;
            p.comp = comp;
            p.made = true;
            p.self = fr;
            p.skel = fr ? hs : nullptr;
            p.vis = true;
            cl.push_back(std::move(p));
            m[i] = (int)cl.size() - 1;
        }
        // A part the make loop did not try is as unmade as one that failed.
        if (genMk)
            g_genMkFail += mkc.capped + mkc.noroom + mkc.own_face;
    }
    std::vector<char> used(cl.size(), 0);
    for (size_t i = 0; i < host.size(); ++i)
    {
        if (m[i] < 0)
            continue;
        used[m[i]] = 1;
        const Part &h = host[i];
        Part &c = cl[m[i]];
        if (!c.comp)
            continue;
        bool prop = special_key(h.key) && !body_key(h.key);
        // The body root (CharacterMesh0) is never a generator-made part, so
        // the "no copy yet" guard used to leave Korshunov and the Ward
        // soldiers on the default SK_ful_sta_03 body forever. The body always
        // follows the host; only the modular parts wait for their copy.
        if (s2nat::look_mesh_skip(natg, special_key(h.key), body_key(h.key), h.mesh != c.mesh, c.made))
            continue;
        bool meshSet = false;
        if (wpn_key(h.key))
            continue;
        if (!h.mesh.empty() && h.mesh != c.mesh)
        {
            if (UObject *ms = find_asset(u2w(unpack_path(h.mesh))))
            {
                Call s(c.comp, STR("SetSkeletalMeshAsset"));
                s.ob(STR("NewMesh"), ms);
                bool ok = s.run();
                if (!ok)
                {
                    Call s2(c.comp, STR("SetSkinnedAssetAndUpdate"));
                    s2.ob(STR("NewMesh"), ms).bl(STR("bReinitPose"), true);
                    ok = s2.run();
                }
                ok ? ++g_lookSet : ++g_lookFail;
                meshSet = ok;
            }
            else
                ++g_lookFail;
        }
        for (size_t k = 0; k < h.mats.size(); ++k)
        {
            if (h.mats[k].empty() || (!meshSet && k < c.mats.size() && c.mats[k] == h.mats[k]))
                continue;
            if (UObject *mt = find_asset(u2w(unpack_path(h.mats[k]))))
            {
                Call s(c.comp, STR("SetMaterial"));
                s.i(STR("ElementIndex"), (int64_t)k).ob(STR("Material"), mt);
                s.run() ? ++g_lookSet : ++g_lookFail;
            }
            else
                ++g_lookFail;
        }
        if (C.natlooksec && h.ext && (h.mesh.empty() || h.mesh == c.mesh || meshSet))
        {
            sec_apply(c.comp, h.hid);
            cpd_apply(c.comp, h.cpd);
            if (C.natmidsc)
                mid_apply(c.comp, h.sc);
        }
        if (!mut && !prop && (h.vis != c.vis || meshSet || c.made))
        {
            Call s(c.comp, STR("SetVisibility"));
            s.bl(STR("bNewVisibility"), h.vis).bl(STR("bPropagateToChildren"), false);
            s.run();
        }
        if (c.made && c.self)
            face_setup(c.comp, prop_obj(a, STR("Mesh")));
    }
    for (size_t j = 0; j < cl.size(); ++j)
        if (!natg && !mut && !used[j] && cl[j].vis && cl[j].comp && !special_key(cl[j].key))
        {
            Call s(cl[j].comp, STR("SetVisibility"));
            s.bl(STR("bNewVisibility"), false).bl(STR("bPropagateToChildren"), false);
            s.run();
        }
    std::vector<Part> after;
    parts_of(a, after, true);
    mism = look_diff(host, after, why, natg || mut, mut, genMk);
    // A host generator look that is not on the copy stays a mismatch, so the caller applies it again:
    // the copy may have had no generator object yet, or the picks may not have taken.
    const bool picksSame = natg && gen_same(a, gs);
    const s2nlg::Miss lookMiss = s2nlg::classify(!gs.empty(), natg, g_genApplyMiss, picksSame, mkc);
    bool gaveUp = false;
    if (look_miss_budget(a, gs, lookMiss, gaveUp))
        mism += s2nlg::mism_add(lookMiss);
    if (lookMiss != s2nlg::Miss::none && lookMiss != s2nlg::Miss::unmade && why)
        *why += lookMiss == s2nlg::Miss::picks_differ ? std::string(" gerador")
                                                      : std::string(" gerador:") + s2nlg::miss_name(lookMiss);
    look_miss_note(a, gs, lookMiss, mkc.unmade(), gaveUp);
    if (gmiss > 0)
    {
        mism += gmiss;
        if (why && why->size() < 300)
            *why += gmw;
    }
}
} // namespace s2nat_impl

using namespace s2nat_impl;

extern "C" bool s2n_nat_body_picks(uint64_t actorAddr, char *out, int cap)
{
    if (out && cap > 0)
        out[0] = 0;
    if (!actorAddr || !out || cap <= 0)
        return false;
    uintptr_t gen = gen_of(reinterpret_cast<UObject *>(static_cast<uintptr_t>(actorAddr)));
    if (!gen)
        return false;
    uint32_t s118 = 0, ids[48] = {};
    const int n = gen_read(gen, &s118, ids, 48);
    if (n <= 0)
        return false;
    std::string o;
    char b[256];
    for (int i = 0; i < n; ++i)
    {
        gen_cstr(ids[i], b, sizeof b);
        if (!b[0] || strcmp(b, "-") == 0 || _stricmp(b, "Empty") == 0)
            continue;
        if (!o.empty())
            o += '/';
        o += b;
    }
    if (o.empty() || o.size() >= static_cast<size_t>(cap))
        return false;
    memcpy(out, o.c_str(), o.size() + 1);
    return true;
}

extern "C" bool s2n_nat_redress_ex(uint64_t actorAddr, const char *meshGenSid, const char *helmetMeshSid, bool force,
                                   char *picksOut, int picksCap, int *noopOut, const char *picksList)
{
    if (picksOut && picksCap > 0)
        picksOut[0] = 0;
    if (noopOut)
        *noopOut = 0;
    if (!actorAddr || !meshGenSid || !meshGenSid[0])
        return false;
    if (!g_genRedress || !g_genSid || !g_genTab)
        return false;
    UObject *a = reinterpret_cast<UObject *>(static_cast<uintptr_t>(actorAddr));
    uintptr_t gen = gen_of(a);
    if (!gen)
        return false;

    const std::string want(meshGenSid);
    const std::string wantHelmet(helmetMeshSid ? helmetMeshSid : "");
    const std::string wantPicks(picksList ? picksList : "");
    std::string beforeSid;
    const std::string beforePicks = gen_picks(gen, &beforeSid);

    if (!force && beforeSid == want && wantHelmet.empty() && wantPicks.empty())
    {
        if (noopOut)
            *noopOut = 1;
        if (picksOut && picksCap > 0)
            snprintf(picksOut, static_cast<size_t>(picksCap), "%s", beforePicks.c_str());
        return true;
    }

    uint32_t sidId = g_genSid(g_genTab, u2w(want).c_str(), 1);
    if (!sidId)
        return false;
    g_genPend = 0;
    g_genN = 0;
    g_genArmorPend = gen;
    g_genArmorSid = want;
    g_genArmorHelmet = wantHelmet;
    g_genArmorPicks = wantPicks;
    g_genArmorActive = (g_genDet != nullptr && g_genTramp != 0);
    bool ran = gen_redress_seh(a, &sidId);
    g_genArmorActive = false;
    g_genArmorPend = 0;
    g_genArmorSid.clear();
    g_genArmorHelmet.clear();
    g_genArmorPicks.clear();
    if (!ran)
        return false;

    std::string afterSid;
    const std::string afterPicks = gen_picks(gen_of(a), &afterSid);
    if (picksOut && picksCap > 0)
        snprintf(picksOut, static_cast<size_t>(picksCap), "%s", afterPicks.c_str());
    if (noopOut)
        *noopOut = (afterSid == beforeSid && afterPicks == beforePicks) ? 1 : 0;
    return afterSid == want;
}

extern "C" bool s2n_nat_redress(uint64_t actorAddr, const char *meshGenSid)
{
    return s2n_nat_redress_ex(actorAddr, meshGenSid, nullptr, false, nullptr, 0, nullptr, nullptr);
}
