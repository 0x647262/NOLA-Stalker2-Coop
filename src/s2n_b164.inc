#include "s2n_b164_tab.inc"

    auto obj_from_addr(uint64_t a) -> UObject*
    {
        auto p = static_cast<uintptr_t>(a);
        if (p < 0x10000 || (p & 7) != 0) return nullptr;
        __try
        {
            int32_t idx = reinterpret_cast<const UObject*>(p)->GetInternalIndex();
            if (idx < 0 || idx >= FUObjectArray::GetNumElements()) return nullptr;
            FUObjectItem* it = FUObjectArray::IndexToObject(idx);
            if (!it || reinterpret_cast<uintptr_t>(it->GetUObject()) != p) return nullptr;
            if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21)))) return nullptr;
            return reinterpret_cast<UObject*>(p);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    auto interaction_set(UObject* a, bool on) -> int
    {
        std::vector<UObject*> l;
        comps_of(a, STR("/Script/Stalker2.InteractionComponent"), l);
        if (l.empty()) if (UObject* n = prop_obj(a, STR("NPCComponent"))) l.push_back(n);
        int n = 0;
        for (UObject* c : l)
            if (c && s2inter::flip(stock_owned(c), true, prop_bool(c, STR("bIsInteractionActive"), !on), on)) { if (c_set_bool(c, STR("SetInteractionActive"), STR("bActive"), on)) ++n; }
        return n;
    }

    struct LkSlot { std::string key; double since = 0; bool capLog = false, ageLog = false; };
    std::unordered_map<std::string, LkSlot> g_lk;
    auto lk_hold_api(const std::string& slot, const std::string& key, double age, double lease, double hmax) -> std::string
    {
        double now = now_s();
        LkSlot& s = g_lk[slot];
        if (key != s.key) { s.key = key; s.since = now; s.capLog = false; s.ageLog = false; }
        std::string r = key;
        if (!key.empty() && !slot.empty() && slot[0] == 'r' && age > lease)
        {
            r.clear();
            if (!s.ageLog) { s.ageLog = true; logl("npc.b164_lease act=release why=peer_stale slot=" + slot + " key=" + lf_q(key) + " age_s=" + std::to_string((int)age) + " lease_s=" + std::to_string((int)lease)); }
        }
        else if (!key.empty() && hmax > 0 && now - s.since > hmax)
        {
            r.clear();
            if (!s.capLog) { s.capLog = true; logl("npc.b164_lease act=release why=max_hold slot=" + slot + " key=" + lf_q(key) + " max_s=" + std::to_string((int)hmax)); }
        }
        return r;
    }
    struct OffE { WRef r; double at = 0; };
    std::unordered_map<uintptr_t, OffE> g_off;
    auto lk_off_api(uint64_t a, int on, double lease) -> int
    {
        double now = now_s();
        int n = 0;
        if (a != 0 && on)
        {
            auto p = static_cast<uintptr_t>(a);
            auto it = g_off.find(p);
            if (it == g_off.end() || !it->second.r.get())
            {
                UObject* o = obj_from_addr(a);
                if (o) { OffE e; e.r.set(o); e.at = now; g_off[p] = e; }
            }
            else it->second.at = now;
            return 0;
        }
        for (auto it = g_off.begin(); it != g_off.end();)
        {
            if (now - it->second.at <= lease) { ++it; continue; }
            if (UObject* o = it->second.r.get())
            {
                int k = interaction_set(o, true);
                ++n;
                logl("npc.b164_lease act=restore_inter body=" + lf_q(w2u(o->GetName())) + " lease_s=" + std::to_string((int)lease) + " comps=" + std::to_string(k));
            }
            it = g_off.erase(it);
        }
        return n;
    }

    struct SwE { WRef loot, src; std::string hid; bool nat = false; double at = 0; };
    std::vector<SwE> g_sw;
    int g_swN = 0, g_unswN = 0;
    auto swapped_src(UObject* a) -> bool
    {
        if (!a) return false;
        for (auto& s : g_sw) if (s.src.raw == a) return true;
        return false;
    }
    auto cl_swap_api(const std::string& hid, uint64_t la, uint64_t sa, int& mism) -> bool
    {
        UObject* loot = obj_from_addr(la);
        UObject* src = sa != 0 ? obj_from_addr(sa) : nullptr;
        bool nat = false;
        if (!src)
        {
            Ent* e = shown_by_nm(suffix_of(hid), true);
            src = e ? e->body.get() : nullptr;
            nat = src != nullptr;
        }
        if (!loot || !src || loot == src) return false;
        for (auto it = g_sw.begin(); it != g_sw.end();)
            if (it->hid == hid || it->loot.raw == loot) it = g_sw.erase(it); else ++it;
        std::vector<Part> ps;
        parts_of(src, ps);
        std::string look = look_str(ps);
        { std::string g = gen_str(src); if (!g.empty()) look += (look.empty() ? "" : "|") + std::string("MeshGen:0@") + g + "@@1"; }
        if (UObject* m = prop_obj(loot, STR("Mesh")))
        { Call s(m, STR("SetVisibility")); s.bl(STR("bNewVisibility"), true).bl(STR("bPropagateToChildren"), true); s.run(); }
        mism = -1;
        std::string why;
        if (!look.empty()) apply_look(loot, look, mism, &why);
        set_hidden(src, true);
        interaction_off(src);
        SwE s; s.loot.set(loot); s.src.set(src); s.hid = hid; s.nat = nat; s.at = now_s();
        g_sw.push_back(s);
        ++g_swN;
        char b[400];
        snprintf(b, sizeof b, "npc.b164_swap hid=%s src=%s kind=%s parts=%d mism=%d why=%s",
                 hid.c_str(), lf_q(w2u(src->GetName())).c_str(), nat ? "nat_copy" : "client_twin", (int)ps.size(), mism, why.empty() ? "none" : lf_q(why.substr(0, 160)).c_str());
        logl(b);
        return true;
    }
    auto cl_swap_tick_api() -> int
    {
        for (auto it = g_sw.begin(); it != g_sw.end();)
        {
            UObject* l = it->loot.get();
            UObject* s = it->src.get();
            if (!s) { it = g_sw.erase(it); continue; }
            double x = 0, y = 0, z = 0;
            bool gone = !l || prop_bool(l, STR("bHidden"), false) || (loc_of(l, x, y, z) && pooled(x, y));
            if (gone)
            {
                set_hidden(s, false);
                interaction_off(s);
                ++g_unswN;
                logl("npc.b164_unswap hid=" + it->hid + " src=" + lf_q(w2u(s->GetName())));
                it = g_sw.erase(it);
                continue;
            }
            if (!prop_bool(s, STR("bHidden"), true)) { set_hidden(s, true); interaction_off(s); }
            ++it;
        }
        return (int)g_sw.size();
    }

    auto qi_npcadd_api(const std::string& s) -> bool
    {
        static std::unordered_set<std::string> S;
        if (S.empty()) for (const char* const* p = kQiNpcAdd; *p; ++p) S.insert(*p);
        return !s.empty() && S.count(s) > 0;
    }
    auto qr_npc_api(const std::string& s, std::string& guid) -> bool
    {
        static std::unordered_map<std::string, std::string> M;
        if (M.empty()) for (const QrRow* r = kQrNpc; r->sid; ++r) M[r->sid] = r->guid;
        auto it = M.find(s);
        if (it == M.end()) return false;
        guid = it->second;
        return true;
    }
    auto b164_status_api() -> std::string
    {
        char b[200];
        snprintf(b, sizeof b, "b164: leases=%d claims_off=%d swap_pairs=%d swaps=%d unswaps=%d qi_npc=%d qr_npc=%d",
                 (int)g_lk.size(), (int)g_off.size(), (int)g_sw.size(), g_swN, g_unswN,
                 (int)(sizeof(kQiNpcAdd) / sizeof(kQiNpcAdd[0])) - 1, (int)(sizeof(kQrNpc) / sizeof(kQrNpc[0])) - 1);
        return b;
    }
