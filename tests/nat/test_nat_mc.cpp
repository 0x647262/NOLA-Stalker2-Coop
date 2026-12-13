#define NOMINMAX
#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "../../src/s2n_mc.h"
#include "../../src/s2n_client_logic.h"
#include "../../src/s2n_nat_api.h"
#include "../../src/s2n_nd_logic.h"
#include "../../src/s2n_visual_logic.h"
#include "../../src/s2n_offsets.h"
#include "../../src/s2m_cgcmc_logic.h"
#include <fstream>
#include <sstream>

#include "../../src/s2n_ag.h"
namespace ag = s2n_ag;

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

namespace legacy
{
struct VRow
{
    double x, y, z;
    const char *kind;
    const char *sid;
};
struct VPos
{
    uintptr_t o;
    double x, y;
};
int vend_pick(const VRow *kVend, size_t n, double natvendr, const std::vector<VPos> &live, double cx, double cy,
              double R, std::unordered_set<uintptr_t> &out)
{
    out.clear();
    int rows = 0;
    const double vr2 = natvendr * natvendr, R2 = (R + natvendr) * (R + natvendr);
    for (size_t i = 0; i < n; ++i)
    {
        const VRow &v = kVend[i];
        if ((v.x - cx) * (v.x - cx) + (v.y - cy) * (v.y - cy) > R2)
            continue;
        ++rows;
        uintptr_t best = 0;
        double bd = vr2;
        for (const VPos &p : live)
        {
            double d = (p.x - v.x) * (p.x - v.x) + (p.y - v.y) * (p.y - v.y);
            if (d < bd)
            {
                bd = d;
                best = p.o;
            }
        }
        if (best)
            out.insert(best);
    }
    return rows;
}

std::vector<uintptr_t> select(double rx, double ry, const std::vector<s2nmc::Item> &items, double R, double hys,
                              int max, const std::unordered_set<uintptr_t> &sel,
                              const std::unordered_set<uintptr_t> &dropped)
{
    struct Cand
    {
        uintptr_t o;
        double d2;
        bool alive;
        double rk;
        int ci;
    };
    std::vector<Cand> cs;
    const double R2 = R * R;
    const double hy = std::max(1.0, hys), Rh = R * hy, Rh2 = Rh * Rh;
    for (const auto &it : items)
    {
        double d2 = (it.x - rx) * (it.x - rx) + (it.y - ry) * (it.y - ry);
        if (d2 <= (sel.count(it.key) ? Rh2 : R2))
            cs.push_back({it.key, d2, true, sel.count(it.key) ? d2 / (hy * hy) : d2, 0});
    }
    std::sort(cs.begin(), cs.end(), [](const Cand &a, const Cand &b) { return a.rk < b.rk; });
    std::vector<uintptr_t> ord;
    for (const auto &c : cs)
    {
        if ((int)ord.size() >= max)
            break;
        if (dropped.count(c.o))
            continue;
        ord.push_back(c.o);
    }
    return ord;
}

struct Sel
{
    std::string rec, mm, bb, look;
    bool ok = true, fixed = false;
    int uid = 0;
    int lookSent = 0;
};
struct St
{
    double lookRR = 0;
    size_t rr = 0;
    int looks = 0, sent = 0;
    size_t mBytes = 0;
};
std::string snapshot(std::vector<Sel> &order, St &H, double now, int natlookn, int natlookmax, double natlookp,
                     const std::string &t, const std::string &nu, const std::string &nd)
{
    std::string nn, nl, mm, bb;
    int n = 0;
    for (Sel &s : order)
    {
        if (!s.ok)
            continue;
        if (!s.mm.empty())
        {
            if (!mm.empty())
                mm += ";";
            mm += s.mm;
        }
        if (!s.bb.empty())
        {
            if (!bb.empty())
                bb += ";";
            bb += s.bb;
        }
        if (!nn.empty())
            nn += ";";
        nn += s.rec;
        ++n;
        if (!s.fixed && s.lookSent < natlookn && !s.look.empty() &&
            (nl.empty() || (int)(nl.size() + s.look.size()) < natlookmax))
        {
            if (!nl.empty())
                nl += ";";
            nl += std::to_string(s.uid) + "=" + s.look;
            ++s.lookSent;
            ++H.looks;
        }
    }
    if (!order.empty() && now - H.lookRR >= natlookp)
    {
        H.lookRR = now;
        H.rr = (H.rr + 1) % order.size();
        Sel &it = order[H.rr];
        if (!it.fixed && !it.look.empty() && it.lookSent >= natlookn &&
            (nl.empty() || (int)(nl.size() + it.look.size()) < natlookmax))
        {
            if (!nl.empty())
                nl += ";";
            nl += std::to_string(it.uid) + "=" + it.look;
            ++H.looks;
        }
    }
    H.sent += n;
    if (n == 0)
        return nu.empty() ? nd : "#NN:t" + t + ";" + nu + nd;
    if (!nu.empty())
        nn += ";" + nu;
    if (!mm.empty())
    {
        nn += ";" + mm;
        H.mBytes += mm.size();
    }
    if (!bb.empty())
        nn += ";" + bb;
    std::string out = "#NN:t" + t + ";" + nn;
    if (!nl.empty())
        out += "#NL:" + nl;
    out += nd;
    return out;
}

struct AgOld
{
    volatile uint32_t tid;
    volatile uint8_t on;
    uint8_t pad[3];
    volatile LONG hits;
};
ag::AgStubs emit(uint8_t *st, uint8_t *base, AgOld *d)
{
    uint8_t *Pid = base + 0x9eec140;
    uint8_t *tid = reinterpret_cast<uint8_t *>(const_cast<uint32_t *>(&d->tid));
    uint8_t *on = reinterpret_cast<uint8_t *>(const_cast<uint8_t *>(&d->on));
    uint8_t *hits = reinterpret_cast<uint8_t *>(const_cast<LONG *>(&d->hits));
    ag::AgEmit e{st};
    ag::AgStubs s{};
    s.a = e.p;
    e.b({0x3B, 0x05});
    e.rel(Pid);
    e.b({0x0F, 0x84});
    e.rel(base + 0xb852e8);
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *aNo = e.j8();
    e.b({0x3B, 0x05});
    e.rel(tid);
    e.b({0x0F, 0x84});
    e.rel(base + 0xb852e8);
    e.at(aNo);
    e.b({0xE9});
    e.rel(base + 0xb84f05);
    s.b = e.p;
    e.b({0x8B, 0x2D});
    e.rel(Pid);
    e.b({0x66, 0x45, 0x0F, 0x57, 0xFF});
    e.b({0x39, 0xEF});
    e.b({0x0F, 0x84});
    e.rel(base + 0xb850e0);
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *bNp = e.j8();
    e.b({0x3B, 0x3D});
    e.rel(tid);
    e.b({0x75});
    uint8_t *bNp2 = e.j8();
    e.b({0xF0, 0xFF, 0x05});
    e.rel(hits);
    e.b({0xE9});
    e.rel(base + 0xb850e0);
    e.at(bNp);
    e.at(bNp2);
    e.b({0x66, 0x45, 0x0F, 0x28, 0xF8});
    e.b({0xE9});
    e.rel(base + 0xb850e0);
    s.c = e.p;
    e.b({0x31, 0xC0, 0x39, 0xEF});
    e.b({0x74});
    uint8_t *c1 = e.j8();
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *c0a = e.j8();
    e.b({0x3B, 0x3D});
    e.rel(tid);
    e.b({0x75});
    uint8_t *c0b = e.j8();
    e.at(c1);
    e.b({0xB0, 0x01});
    e.at(c0a);
    e.at(c0b);
    e.b({0x31, 0xD2, 0x3B, 0x0D});
    e.rel(Pid);
    e.b({0x74});
    uint8_t *d1 = e.j8();
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *d0a = e.j8();
    e.b({0x3B, 0x0D});
    e.rel(tid);
    e.b({0x75});
    uint8_t *d0b = e.j8();
    e.at(d1);
    e.b({0xB2, 0x01});
    e.at(d0a);
    e.at(d0b);
    e.b({0xE9});
    e.rel(base + 0xb851c9);
    return s;
}
} // namespace legacy

static void t_pick()
{
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> U(-20000, 20000);
    int same = 0;
    for (int it = 0; it < 2000; ++it)
    {
        std::vector<s2nmc::Item> items;
        int n = 5 + (int)(rng() % 40);
        for (int i = 0; i < n; ++i)
            items.push_back({(uintptr_t)(1000 + i), U(rng) * 0.6, U(rng) * 0.6});
        if (it % 3 == 0)
            for (int i = 0; i < 5; ++i)
                items.push_back({(uintptr_t)(5000 + i), 100.0 * (i % 2), 0.0});
        std::unordered_set<uintptr_t> sel, dropped;
        for (auto &x : items)
        {
            if (rng() % 3 == 0)
                sel.insert(x.key);
            if (rng() % 11 == 0)
                dropped.insert(x.key);
        }
        double rx = U(rng) * 0.3, ry = U(rng) * 0.3, hys = 1.0 + (rng() % 3) * 0.1;
        auto want = legacy::select(rx, ry, items, 7000, hys, 8, sel, dropped);
        auto got =
            s2nmc::pick({{rx, ry}}, items, 7000, hys, 8, {sel}, [&](uintptr_t k) { return dropped.count(k) > 0; });
        same += got.per[0] == want && got.all == want;
    }
    CHECK(same == 2000, "one player pick = legacy select: %d/2000", same);

    std::vector<s2nmc::Pt> cs = {{0, 0}, {100000, 0}, {0, 100000}, {100000, 100000}};
    std::vector<s2nmc::Item> items;
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < 12; ++i)
            items.push_back({(uintptr_t)(c * 100 + i + 1), cs[c].x + 300.0 * i, cs[c].y});
    for (size_t np = 1; np <= 4; ++np)
    {
        std::vector<s2nmc::Pt> c2(cs.begin(), cs.begin() + (long)np);
        auto pk = s2nmc::pick(c2, items, 7000, 1.0, 8, {}, nullptr);
        CHECK(pk.all.size() == 8 * np, "%zu spread players: union %zu want %zu", np, pk.all.size(), 8 * np);
        bool okOwn = true;
        for (size_t i = 0; i < pk.all.size(); ++i)
            okOwn = okOwn && pk.own[i] == (int)((pk.all[i] - 1) / 100);
        CHECK(okOwn, "%zu spread players: owner = nearest player", np);
        for (size_t c = 0; c < np; ++c)
            CHECK(pk.per[c].size() == 8, "player %zu got %zu", c, pk.per[c].size());
    }
    std::vector<s2nmc::Pt> together = {{0, 0}, {50, 0}, {0, 50}, {-50, 0}};
    auto pk = s2nmc::pick(together, items, 7000, 1.0, 8, {}, nullptr);
    CHECK(pk.all.size() == 8, "4 players together: union %zu want 8 (no duplicates)", pk.all.size());
    std::vector<s2nmc::Pt> pair = {{0, 0}, {3300, 0}};
    pk = s2nmc::pick(pair, items, 7000, 1.0, 8, {}, nullptr);
    CHECK(pk.all.size() == 12, "2 players 33 m apart cover 12 NPCs: %zu", pk.all.size());
    std::vector<s2nmc::Item> edge = {{1, 7500, 0}};
    pk = s2nmc::pick({{0, 0}}, edge, 7000, 1.1, 8, {std::unordered_set<uintptr_t>{1}}, nullptr);
    CHECK(pk.all.size() == 1, "hysteresis keeps a listed NPC at 75 m");
    pk = s2nmc::pick({{0, 0}}, edge, 7000, 1.1, 8, {std::unordered_set<uintptr_t>{}}, nullptr);
    CHECK(pk.all.empty(), "unlisted NPC at 75 m stays out");
    pk = s2nmc::pick({{0, 0}, {7400, 0}}, edge, 7000, 1.0, 8, {}, nullptr);
    CHECK(pk.all.size() == 1 && pk.own[0] == 1, "second player brings the NPC in and owns it");
    std::vector<s2nmc::Item> spread = {{1, 30000, 0}, {2, 9000, 0}, {3, 200000, 0}};
    s2nmc::Pt host{30500, 0};
    pk = s2nmc::pick({{0, 0}}, spread, 10070, 1.0, 1 << 30, {}, nullptr, nullptr, &host);
    CHECK(pk.all.size() == 2 && pk.per[0].size() == 2,
          "host centre: NPCs near the host and the client both go to the client view (%zu)", pk.all.size());
    pk = s2nmc::pick({{0, 0}}, spread, 10070, 1.0, 1 << 30, {}, nullptr);
    CHECK(pk.all.size() == 1 && pk.all[0] == 2, "no host centre: only the NPC within R of the client (%zu)",
          pk.all.size());
    pk = s2nmc::pick({{0, 0}}, spread, 7000, 1.0, 1 << 30, {}, nullptr);
    CHECK(pk.all.empty(), "old 70 m radius drops the NPC at 90 m");
    // cliR = 18000 (180 m): host corpse at 305 m stays in pk.all for H.fd, excluded from pk.per[0]; 160 m sightline
    // stays in pk.per[0].
    pk = s2nmc::pick({{0, 0}}, spread, 10070, 1.0, 1 << 30, {}, nullptr, nullptr, &host, 18000.0);
    CHECK(pk.all.size() == 2 && pk.per[0].size() == 1 && pk.per[0][0] == 2,
          "cliR=18000: 305m host-adjacent NPC preserved in pk.all (%zu) and excluded from pk.per[0] (%zu)",
          pk.all.size(), pk.per[0].size());
    std::vector<s2nmc::Item> sight = {{4, 16000, 0}, {5, 30500, 0}};
    s2nmc::Pt hostSight{17000, 0};
    pk = s2nmc::pick({{0, 0}}, sight, 10070, 1.0, 1 << 30, {}, nullptr, nullptr, &hostSight, 18000.0);
    CHECK(pk.per[0].size() == 1 && pk.per[0][0] == 4,
          "cliR=18000: 160m sightline NPC near host included in pk.per[0] (%zu)", pk.per[0].size());
}

static void t_hdr()
{
    std::vector<const s2nmc::Chunk *> ord;
    std::vector<int *> lp;
    s2nmc::ViewSt vs{0, 0};
    s2nmc::Out st;
    CHECK(s2nmc::assemble("5", ord, lp, vs, {1, 100, 2.0}, 1, "", "", st).empty(),
          "empty list without header sends nothing (old)");
    CHECK(s2nmc::assemble("5", ord, lp, vs, {1, 100, 2.0}, 1, "", "", st, "r10070") == "#NN:t5;r10070;",
          "empty list with header still sends a snapshot");
    s2nmc::Chunk c;
    c.ok = true;
    c.uid = 7;
    c.rec = "7,1";
    int ls = 9;
    ord.push_back(&c);
    lp.push_back(&ls);
    CHECK(s2nmc::assemble("5", ord, lp, vs, {1, 100, 2.0}, 1, "", "", st, "r10070") == "#NN:t5;r10070;7,1",
          "header sits before the rows");
}

static void t_vend()
{
    std::vector<legacy::VRow> rows = {
        {0, 0, 0, "v", "a"}, {9000, 0, 0, "v", "b"}, {50000, 0, 0, "v", "c"}, {0, 60000, 0, "v", "d"}};
    struct VPos
    {
        uintptr_t o;
        double x, y;
    };
    std::vector<VPos> live = {{11, 100, 0}, {12, 9100, 0}, {13, 50200, 0}, {14, 0, 60300}, {15, 40000, 40000}};
    std::vector<legacy::VPos> lv;
    for (auto &p : live)
        lv.push_back({p.o, p.x, p.y});
    std::mt19937 rng(3);
    int same = 0;
    for (int it = 0; it < 500; ++it)
    {
        double cx = (double)(rng() % 70000) - 5000, cy = (double)(rng() % 70000) - 5000;
        std::unordered_set<uintptr_t> a, b;
        int ra = legacy::vend_pick(rows.data(), rows.size(), 1500, lv, cx, cy, 7000, a);
        int rb = s2nmc::vend_rows(rows.data(), rows.size(), live, {{cx, cy}}, 7000, 1500, b);
        same += ra == rb && a == b;
    }
    CHECK(same == 500, "vend one player = legacy: %d/500", same);
    std::unordered_set<uintptr_t> out;
    int r = s2nmc::vend_rows(rows.data(), rows.size(), live, {{0, 0}, {50000, 0}, {0, 60000}}, 7000, 1500, out);
    CHECK(r == 3 && out.size() == 3 && out.count(11) && !out.count(12) && out.count(13) && out.count(14),
          "3 players: vendors near each player kept (rows=%d n=%zu)", r, out.size());
}

static void t_assemble()
{
    std::mt19937 rng(11);
    int same = 0, frames = 0;
    for (int run = 0; run < 200; ++run)
    {
        int n = (int)(rng() % 10);
        std::vector<legacy::Sel> old(n);
        std::vector<s2nmc::Chunk> ch(n);
        std::vector<int> ls(n, 0);
        legacy::St H;
        H.lookRR = 0;
        s2nmc::ViewSt vs{0, 0};
        double now = 100;
        int lookn = 1 + (int)(rng() % 4), lookmax = 200 + (int)(rng() % 1400);
        for (int f = 0; f < 60; ++f)
        {
            for (int i = 0; i < n; ++i)
            {
                auto &o = old[(size_t)i];
                if (f == 0 || rng() % 10 == 0)
                {
                    o.uid = 100 + i;
                    o.look = rng() % 5 ? std::string(30 + rng() % 400, (char)('a' + i)) : std::string();
                    o.lookSent = 0;
                    ls[(size_t)i] = 0;
                }
                o.ok = rng() % 7 != 0;
                o.fixed = rng() % 6 == 0;
                o.rec = o.ok ? std::to_string(o.uid) + ",1,2,3," + std::to_string(rng() % 1000) : std::string();
                o.mm = o.ok && rng() % 3 == 0 ? "m" + std::to_string(o.uid) + ",b,1,2,/x" : std::string();
                o.bb = o.ok && rng() % 4 == 0 ? "b" + std::to_string(o.uid) + ",1,2" : std::string();
                auto &c = ch[(size_t)i];
                c.ok = o.ok;
                c.uid = o.uid;
                c.fixed = o.fixed;
                c.look = &o.look;
                c.rec = o.rec;
                c.mm = o.mm;
                c.bb = o.bb;
                if (o.lookSent != ls[(size_t)i])
                    ls[(size_t)i] = o.lookSent;
            }
            std::vector<const s2nmc::Chunk *> ord;
            std::vector<int *> lp;
            std::vector<int> mine = ls;
            for (int i = 0; i < n; ++i)
            {
                ord.push_back(&ch[(size_t)i]);
                lp.push_back(&mine[(size_t)i]);
            }
            std::string nu = rng() % 5 == 0 ? "u1,2,3" : std::string();
            std::string nd = rng() % 6 == 0 ? "#ND:x" : std::string();
            std::string t = std::to_string(1000 + f);
            s2nmc::Out st;
            std::string b = s2nmc::assemble(t, ord, lp, vs, {lookn, lookmax, 2.0}, now, nu, nd, st);
            std::string a = legacy::snapshot(old, H, now, lookn, lookmax, 2.0, t, nu, nd);
            for (int i = 0; i < n; ++i)
                ls[(size_t)i] = mine[(size_t)i];
            bool eq = a == b && vs.rr == H.rr && vs.lookRR == H.lookRR;
            for (int i = 0; i < n; ++i)
                eq = eq && old[(size_t)i].lookSent == ls[(size_t)i];
            same += eq;
            ++frames;
            now += 0.1 * (1 + rng() % 30);
        }
    }
    CHECK(same == frames, "assemble one view = old host_snapshot bytes: %d/%d frames", same, frames);
}

struct Io
{
    uint32_t eax, ecx, edi, edx, ebp, oeax, oedx, pad;
    uint64_t x8, x15, ox15;
};

static uint8_t *g_base = nullptr;
static void commit(uint8_t *p, size_t n)
{
    VirtualAlloc(p, n, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
}

static uint8_t *thunk(uint8_t *at, uint8_t *stub)
{
    uint8_t *p = at;
    auto b = [&](std::initializer_list<uint8_t> v) {
        for (uint8_t x : v)
            *p++ = x;
    };
    b({0x53, 0x55, 0x57, 0x56, 0x41, 0x54, 0x48, 0x83, 0xEC, 0x20});
    b({0xF3, 0x44, 0x0F, 0x7F, 0x3C, 0x24, 0xF3, 0x44, 0x0F, 0x7F, 0x44, 0x24, 0x10});
    b({0x48, 0x89, 0xCB, 0x8B, 0x03, 0x8B, 0x4B, 0x04, 0x8B, 0x7B, 0x08,
       0x8B, 0x53, 0x0C, 0x8B, 0x6B, 0x10, 0x44, 0x8B, 0x63, 0x10});
    b({0xF3, 0x44, 0x0F, 0x7E, 0x43, 0x20, 0xF3, 0x44, 0x0F, 0x7E, 0x7B, 0x28});
    b({0xE8});
    int32_t r = (int32_t)(stub - (p + 4));
    std::memcpy(p, &r, 4);
    p += 4;
    b({0x89, 0x43, 0x14, 0x89, 0x53, 0x18, 0x66, 0x44, 0x0F, 0xD6, 0x7B, 0x30});
    b({0xF3, 0x44, 0x0F, 0x6F, 0x3C, 0x24, 0xF3, 0x44, 0x0F, 0x6F, 0x44, 0x24, 0x10});
    b({0x48, 0x83, 0xC4, 0x20, 0x41, 0x5C, 0x5E, 0x5F, 0x5D, 0x5B, 0xC3});
    return p;
}

static void pad(uint32_t off, uint32_t id)
{
    uint8_t *p = g_base + off;
    p[0] = 0xC7;
    p[1] = 0x43;
    p[2] = 0x1C;
    std::memcpy(p + 3, &id, 4);
    p[7] = 0xC3;
}

struct Res
{
    uint32_t padA, padB, padC;
    uint32_t oeax, oedx;
    uint64_t x15;
    LONG hits;
};

static void t_aggro()
{
    const size_t span = 0xA000000;
    g_base = static_cast<uint8_t *>(VirtualAlloc(nullptr, span, MEM_RESERVE, PAGE_NOACCESS));
    CHECK(g_base != nullptr, "reserve fake exe region");
    if (!g_base)
        return;
    commit(g_base + 0x9eec000, 0x1000);
    commit(g_base + 0xb84000, 0x2000);
    commit(g_base + 0x9eda000, 0x1000);
    commit(g_base + 0xaee000, 0x2000);
    commit(g_base + 0x1000000, 0x4000);
    pad(0xb852e8, 1);
    pad(0xb84f05, 2);
    pad(0xb850e0, 3);
    pad(0xb851c9, 4);
    pad(0xaeefbe, 1);
    pad(0xaeea4f, 2);
    pad(0xaeec19, 3);
    pad(0xaeecfc, 4);
    const uint32_t PL = 0x1111;
    *reinterpret_cast<uint32_t *>(g_base + 0x9eec140) = PL;
    *reinterpret_cast<uint32_t *>(g_base + 0x9eda140) = PL;
    uint8_t *stN = g_base + 0x1000000;
    uint8_t *stO = g_base + 0x1001000;
    auto *dN = reinterpret_cast<ag::AgData *>(stN + 0x800);
    auto *dO = reinterpret_cast<legacy::AgOld *>(stO + 0x800);
    dN->hits = 0;
    ag::ag_set(dN, nullptr, 0);
    dO->tid = 0xFFFFFFFFu;
    dO->on = 0;
    dO->hits = 0;
    ag::AgStubs sn = ag::ag_emit(stN, g_base, dN);
    ag::AgStubs so = legacy::emit(stO, g_base, dO);
    CHECK(sn.c + 0x100 < stN + 0x800 && so.c + 0x100 < stO + 0x800, "stubs fit below their data");
    uint8_t *th = g_base + 0x1002000;
    using Fn = void (*)(Io *);
    uint8_t *q = th;
    Fn nA = (Fn)q;
    q = thunk(q, sn.a);
    Fn nB = (Fn)q;
    q = thunk(q, sn.b);
    Fn nC = (Fn)q;
    q = thunk(q, sn.c);
    Fn oA = (Fn)q;
    q = thunk(q, so.a);
    Fn oB = (Fn)q;
    q = thunk(q, so.b);
    Fn oC = (Fn)q;
    q = thunk(q, so.c);
    FlushInstructionCache(GetCurrentProcess(), g_base + 0x1000000, 0x4000);
    auto run = [&](Fn A, Fn B, Fn Cc, volatile LONG *hits, uint32_t x, uint32_t y) {
        Res r{};
        Io io{};
        io.eax = x;
        A(&io);
        r.padA = io.pad;
        LONG h0 = *hits;
        io = Io{};
        io.edi = x;
        io.x8 = 0x4142434445464748ull;
        io.x15 = 0x9999;
        B(&io);
        r.padB = io.pad;
        r.x15 = io.ox15;
        r.hits = *hits - h0;
        io = Io{};
        io.edi = x;
        io.ecx = y;
        io.ebp = PL;
        io.eax = 0xDEAD;
        io.edx = 0xBEEF;
        Cc(&io);
        r.padC = io.pad;
        r.oeax = io.oeax & 0xFF;
        r.oedx = io.oedx & 0xFF;
        return r;
    };
    uint32_t vals[] = {PL, 0x2001, 0x2002, 0x2003, 0x2004, 0x3333, 0xFFFFFFFFu};
    int cmpOld = 0, cmpN = 0, cmpModel = 0, nModel = 0;
    for (int n = 0; n <= 4; ++n)
    {
        uint32_t ids[4] = {0x2001, 0x2002, 0x2003, 0x2004};
        ag::ag_set(dN, ids, n);
        dO->on = 0;
        dO->tid = n ? ids[0] : 0xFFFFFFFFu;
        dO->on = n ? 1 : 0;
        for (uint32_t x : vals)
            for (uint32_t y : vals)
            {
                Res a = run(nA, nB, nC, &dN->hits, x, y);
                auto tgt = [&](uint32_t v) {
                    for (int i = 0; i < n; ++i)
                        if (ids[i] == v)
                            return true;
                    return false;
                };
                bool hx = x == PL || tgt(x), hy = y == PL || tgt(y);
                bool m = a.padA == (hx ? 1u : 2u) && a.padB == 3 && a.padC == 4 && a.oeax == (hx ? 1u : 0u) &&
                         a.oedx == (hy ? 1u : 0u) && a.x15 == (hx ? 0ull : 0x4142434445464748ull) &&
                         a.hits == ((x != PL && tgt(x)) ? 1 : 0);
                cmpModel += m;
                ++nModel;
                if (!m)
                    std::printf("  model miss n=%d x=%x y=%x: A=%u B=%u C=%u eax=%u edx=%u x15=%llx hits=%ld\n", n, x,
                                y, a.padA, a.padB, a.padC, a.oeax, a.oedx, (unsigned long long)a.x15, a.hits);
                if (n <= 1)
                {
                    Res b = run(oA, oB, oC, &dO->hits, x, y);
                    ++cmpN;
                    cmpOld += std::memcmp(&a, &b, sizeof a) == 0;
                }
            }
    }
    CHECK(cmpOld == cmpN, "new stub with 0-1 target = old single-tid stub: %d/%d", cmpOld, cmpN);
    CHECK(cmpModel == nModel, "new stub with 0-4 targets = model: %d/%d", cmpModel, nModel);
    VirtualFree(g_base, 0, MEM_RELEASE);
}

static void t_secat()
{
    const float st[3] = {0.f, 1.f, 3.f};
    int how = 0;
    double r = s2nmc::sec_at(st, 3, 4.0, 1.5, 1.8, {1, 1, -1}, how);
    CHECK(std::fabs(r - 1.8) < 1e-6 && how == 0, "secat: inside the section stays: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 1.5, 3.5, {1, 1, -1}, how);
    CHECK(std::fabs(r - 1.5) < 1e-6 && how == 1,
          "secat: a self loop wraps inside the section, never into the exit: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 1.5, 7.5, {1, 1, -1}, how);
    CHECK(std::fabs(r - 1.5) < 1e-6 && how == 1, "secat: several loops wrap: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 0.5, 1.5, {1, 1, -1}, how);
    CHECK(std::fabs(r - 1.5) < 1e-6 && how == 0, "secat: chain into the next section: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 0.5, 3.5, {1, 1, -1}, how);
    CHECK(std::fabs(r - 1.5) < 1e-6 && how == 1, "secat: chain then loop: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 1.5, 3.4, {1, 2, -1}, how);
    CHECK(std::fabs(r - 3.4) < 1e-6 && how == 0, "secat: host chain to the exit follows it: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 3.5, 4.5, {1, 2, -1}, how);
    CHECK(r < 4.0 && r >= 3.0 && how == 2, "secat: never past the montage end: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 0.5, 1.2, {-1, 1, -1}, how);
    CHECK(r < 1.0 && how == 2, "secat: a section that ends the montage keeps the copy at its end: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 1.5, 9.0, {}, how);
    CHECK(r < 4.0 && how == 2, "secat: no host chain clamps only to the montage end: %f %d", r, how);
    r = s2nmc::sec_at(st, 3, 4.0, 1.5, 2.5, {}, how);
    CHECK(std::fabs(r - 2.5) < 1e-6 && how == 0, "secat: no host chain inside the montage is unchanged: %f %d", r, how);
    const float us[3] = {3.f, 0.f, 1.f};
    r = s2nmc::sec_at(us, 3, 4.0, 1.5, 3.5, {0, 2, 2}, how);
    CHECK(std::fabs(r - 1.5) < 1e-6 && how == 1, "secat: unsorted sections: %f %d", r, how);
    const float cov[15] = {0.f,      2.33333f, 4.23333f, 5.33333f, 6.33333f, 7.33333f, 8.33333f, 10.0667f,
                           11.6667f, 12.4667f, 13.5667f, 14.7667f, 15.5667f, 16.5667f, 17.5667f};
    const std::vector<int> hostRight = {4, 5, 4, 5, 9, -1, 7, 9, 14, 14, 14, 14, 14, 14, -1};
    r = s2nmc::sec_at(cov, 15, 17.5667, 7.333, 7.333 + 0.2 * 1.2, hostRight, how, 1e-4);
    CHECK(r > 12.4 && how == 0,
          "secat: 0.1 ms tolerance puts the ms-rounded IdleRight start into IdleLeft and follows the stand-up link: %f "
          "%d",
          r, how);
    r = s2nmc::sec_at(cov, 15, 17.5667, 7.333, 7.333 + 0.2 * 1.2, hostRight, how, 1e-3);
    CHECK(std::fabs(r - 7.573) < 1e-6 && how == 0,
          "secat: 1 ms tolerance keeps the ms-rounded IdleRight start in IdleRight: %f %d", r, how);
    const std::vector<int> hostLeft = {4, 5, 4, 5, -1, 12, 7, 9, 14, 14, 14, 14, 14, 14, -1};
    r = s2nmc::sec_at(cov, 15, 17.5667, 6.333, 6.333 + 0.2 * 1.2, hostLeft, how, 1e-3);
    CHECK(std::fabs(r - 6.573) < 1e-6 && how == 0,
          "secat: IdleLeft start stays in IdleLeft, not one section ahead: %f %d", r, how);
    r = s2nmc::sec_at(cov, 15, 17.5667, 6.333, 6.333 + 1.5 * 1.2, hostLeft, how, 1e-3);
    CHECK(r < 7.34 && r >= 6.33 && how == 2, "secat: a late copy of a host section that ends stays inside it: %f %d", r,
          how);
}

static void t_bandwidth()
{
    const int perNpc[] = {109, 360, 520};
    const char *lbl[] = {"109 B/NPC (idle, log)", "360 B/NPC (mid, log)", "520 B/NPC (combat, log)"};
    std::printf("BANDWIDTH model: per-view NN bytes = sum of chunk bytes of that view's list (natmax=8 per player)\n");
    for (int k = 0; k < 3; ++k)
        for (int np = 1; np <= 4; ++np)
        {
            std::vector<s2nmc::Chunk> ch(8 * (size_t)np);
            for (size_t i = 0; i < ch.size(); ++i)
            {
                ch[i].ok = true;
                ch[i].uid = (int)i + 1;
                ch[i].fixed = true;
                ch[i].rec = std::string((size_t)perNpc[k], 'x');
            }
            auto size_for = [&](size_t first, size_t cnt) {
                std::vector<const s2nmc::Chunk *> ord;
                std::vector<int> l(cnt, 9);
                std::vector<int *> lp;
                for (size_t i = 0; i < cnt; ++i)
                {
                    ord.push_back(&ch[first + i]);
                    lp.push_back(&l[i]);
                }
                s2nmc::ViewSt vs;
                s2nmc::Out st;
                return s2nmc::assemble("1760000000000", ord, lp, vs, {4, 1400, 2.0}, 0, "", "", st).size();
            };
            size_t personal = 0, together = 0;
            for (int v = 0; v < np; ++v)
            {
                personal += size_for((size_t)v * 8, 8);
                together += size_for(0, 8);
            }
            size_t unionCommon = size_for(0, 8 * (size_t)np) * (size_t)np;
            std::printf("  %-26s players=%d spread: host_up=%6zu B/snap (personal) vs %6zu (one shared union NN) | "
                        "together: %6zu B/snap, per view %zu B\n",
                        lbl[k], np, personal, unionCommon, together, together / (size_t)np);
        }
}

static void t_qg()
{
    const std::string Z = "BE942D4E0123456789ABCDEF00000001";
    CHECK(s2nmc::qg_ok(Z), "qg_ok valid");
    CHECK(!s2nmc::qg_ok("00000000000000000000000000000000"), "qg_ok zero guid");
    CHECK(!s2nmc::qg_ok("BE942D4E"), "qg_ok short");
    CHECK(!s2nmc::qg_ok("BE942D4E0123456789ABCDEF0000000G"), "qg_ok non hex");
    int32_t g[4] = {0, 0, 0, 0};
    CHECK(s2nmc::qg_hex(g).empty(), "qg_hex zero is empty");
    CHECK(s2nmc::qg_parse(Z, g), "qg_parse ok");
    CHECK((uint32_t)g[0] == 0xBE942D4Eu && g[3] == 1, "qg_parse words %08X %08X", (uint32_t)g[0], (uint32_t)g[3]);
    CHECK(s2nmc::qg_hex(g) == Z, "qg_hex round trip %s", s2nmc::qg_hex(g).c_str());
    CHECK(s2nmc::qg_up("be942d4e0123456789abcdef00000001") == Z, "qg_up");

    std::string rec = "1488";
    for (int i = 1; i < 21; ++i)
        rec += "," + std::to_string(i);
    CHECK(s2nmc::qg_field(rec).empty(), "21-field row has no guid");
    std::string r22 = s2nmc::with_qg(rec, Z);
    CHECK(r22 == rec + "," + Z, "with_qg appends field 22");
    CHECK(s2nmc::qg_field(r22) == Z, "qg_field reads field 22");
    CHECK(s2nmc::with_qg(rec, "") == rec, "with_qg empty keeps row");
    CHECK(s2nmc::with_qg(rec, "00000000000000000000000000000000") == rec, "with_qg zero keeps row");
    CHECK(s2nmc::qg_field(rec + ",be942d4e0123456789abcdef00000001") == Z, "qg_field uppercases");
    CHECK(s2nmc::qg_field(rec + ",junk").empty(), "qg_field rejects junk");

    std::string nu;
    s2nmc::nu_add(nu, 1488, Z);
    s2nmc::nu_add(nu, 1681, "");
    s2nmc::nu_add(nu, 1426, "be942d4e0123456789abcdef00000002");
    CHECK(nu == "1488/" + Z + ",1681,1426/be942d4e0123456789abcdef00000002", "nu_add format: %s", nu.c_str());
    std::string nu2;
    s2nmc::nu_add(nu2, 7, "BE942D4E0123456789ABCDEF00000002");
    std::vector<std::pair<int32_t, std::string>> got;
    s2nmc::nu_each("u" + nu + "," + nu2, 1, [&](int32_t u, const std::string &q) { got.emplace_back(u, q); });
    CHECK(got.size() == 4, "nu_each count %zu", got.size());
    CHECK(got.size() == 4 && got[0].first == 1488 && got[0].second == Z && got[1].first == 1681 &&
              got[1].second.empty() && got[2].second == "BE942D4E0123456789ABCDEF00000002" && got[3].first == 7 &&
              got[3].second == "BE942D4E0123456789ABCDEF00000002",
          "nu_each values");
    got.clear();
    s2nmc::nu_each("u1488,1681", 1, [&](int32_t u, const std::string &q) { got.emplace_back(u, q); });
    CHECK(got.size() == 2 && got[0].first == 1488 && got[0].second.empty() && got[1].first == 1681,
          "nu_each old format");

    std::unordered_map<int32_t, int *> byUid;
    std::unordered_map<std::string, int *> byQg;
    int zLocal = 2089, other = 1681, same = 1488;
    std::unordered_map<int *, int32_t> uidOf = {{&zLocal, 2089}, {&other, 1681}, {&same, 1488}};
    std::unordered_set<int32_t> rows = {1488, 1681};
    auto uo = [&](int *p) {
        auto it = uidOf.find(p);
        return it == uidOf.end() ? 0 : it->second;
    };
    auto orow = [&](int32_t u) { return rows.count(u) > 0; };
    bool vq = true;
    byQg[Z] = &zLocal;
    CHECK(s2nmc::local_pick(1488, Z, true, byUid, byQg, uo, orow, vq) == &zLocal && vq,
          "local_pick: other uid, same quest guid adopts the local quest actor");
    CHECK(s2nmc::local_pick(1488, Z, false, byUid, byQg, uo, orow, vq) == nullptr && !vq,
          "local_pick: natqg=0 old behaviour");
    CHECK(s2nmc::local_pick(1488, "", true, byUid, byQg, uo, orow, vq) == nullptr && !vq,
          "local_pick: no guid, no match");
    byUid[1488] = &same;
    CHECK(s2nmc::local_pick(1488, Z, true, byUid, byQg, uo, orow, vq) == &same && !vq, "local_pick: same uid wins");
    byUid.clear();
    byQg[Z] = &other;
    CHECK(s2nmc::local_pick(1488, Z, true, byUid, byQg, uo, orow, vq) == nullptr && !vq,
          "local_pick: guid actor holds the uid of another host row");
    rows.erase(1681);
    CHECK(s2nmc::local_pick(1488, Z, true, byUid, byQg, uo, orow, vq) == &other && vq,
          "local_pick: guid actor uid not a host row");
    CHECK(s2nmc::local_pick(0, Z, true, byUid, byQg, uo, orow, vq) == &other && vq, "local_pick: uid 0 row with guid");
}

struct FdPawn
{
    uintptr_t k;
    double born, died, x, y;
    bool quest;
};

static bool fd_listed(bool on, const std::vector<FdPawn> &ps, uintptr_t want, double tEnd,
                      std::vector<std::pair<double, double>> host = {}, bool all = false)
{
    s2nmc::FreshDead fd;
    fd.all = all;
    std::unordered_set<uintptr_t> sel;
    const double R2 = 7000.0 * 7000.0;
    double hx = 0, px = 0;
    bool listed = false;
    size_t hi = 0;
    for (double t = 0; t <= tEnd + 1e-9; t += 1.0)
    {
        while (hi < host.size() && host[hi].first <= t)
        {
            hx = host[hi].second;
            ++hi;
        }
        fd.begin(t, (hx - px) * (hx - px));
        px = hx;
        std::vector<std::pair<uintptr_t, bool>> nb;
        for (const auto &p : ps)
        {
            if (t < p.born)
                continue;
            bool al = t < p.died;
            double d2 = (p.x - hx) * (p.x - hx) + p.y * p.y;
            fd.seen(p.k, al && d2 <= R2, t);
            if (d2 <= R2)
                nb.push_back({p.k, al});
        }
        for (auto &[k, al] : nb)
        {
            bool quest = false;
            for (const auto &p : ps)
                if (p.k == k)
                    quest = p.quest;
            if (!al && !sel.count(k) && !(on && fd.dead_ok(k, t, quest)))
                continue;
            sel.insert(k);
            if (k == want)
                listed = true;
        }
        fd.end(t);
    }
    return listed;
}

static void t_fd()
{
    std::vector<FdPawn> run3 = {{1754, 0.30, 0.55, 400, 0, false}};
    CHECK(!fd_listed(false, run3, 1754, 5),
          "fd: run 3 repro, old rule never lists a bandit alive 0.25 s between two rebuilds");
    CHECK(fd_listed(true, run3, 1754, 5), "fd: natfd lists the bandit that died between two rebuilds");
    std::vector<FdPawn> run1 = {{2367, 0.30, 2.10, 400, 0, false}};
    CHECK(fd_listed(false, run1, 2367, 5) && fd_listed(true, run1, 2367, 5),
          "fd: a bandit alive over a rebuild is listed with both rules");
    std::vector<FdPawn> old = {{9, -100, -50, 400, 0, false}};
    CHECK(!fd_listed(true, old, 9, 5), "fd: a corpse present at the first scan is not listed");
    std::vector<FdPawn> quest = {{11, 0.3, 0.3, 400, 0, true}};
    CHECK(!fd_listed(true, quest, 11, 5), "fd: a body that appears dead with a quest guid is not listed");
    std::vector<FdPawn> walk = {{13, -100, -50, 9000, 0, false}};
    CHECK(!fd_listed(true, walk, 13, 6, {{0, 0}, {2.0, 2500}}),
          "fd: an old corpse seen far and walked up to is not listed");
    std::vector<FdPawn> tele = {{14, 2.6, -50, 50400, 0, false}};
    CHECK(!fd_listed(true, tele, 14, 6, {{0, 0}, {3.0, 50000}}), "fd: corpses around a teleport target are not listed");
    std::vector<FdPawn> bulk = {
        {21, 2.4, 2.4, 400, 0, false}, {22, 2.4, 2.4, 410, 0, false}, {23, 2.4, 2.4, 420, 0, false}};
    int n = 0;
    for (uintptr_t k : {21, 22, 23})
        n += fd_listed(true, bulk, k, 5);
    CHECK(n == 2, "fd: at most 2 new dead bodies per scan, got %d", n);
    s2nmc::FreshDead fd;
    fd.begin(0, 0);
    fd.seen(5, true, 0);
    fd.end(0);
    fd.begin(1, 0);
    fd.seen(5, false, 1);
    CHECK(fd.dead_ok(5, 1, false), "fd: seen alive near, died off the list (natmax overflow) is listed");
    fd.end(1);
    fd.begin(20, 0);
    fd.seen(5, false, 20);
    CHECK(!fd.dead_ok(5, 20, false), "fd: seen alive more than 10 s ago is not listed");
    fd.end(20);
    fd.begin(40, 0);
    CHECK(!fd.scanOk, "fd: a scan gap over 2.5 s (load) only seeds");
    CHECK(s2nmc::dead_row_copy(true, false, false), "fd: client copies a row that arrives dead");
    CHECK(!s2nmc::dead_row_copy(true, false, true), "fd: client does not respawn a dead row whose copy it already had");
    CHECK(!s2nmc::dead_row_copy(false, false, false), "fd: natfd=0 old client rule");
    CHECK(s2nmc::dead_row_copy(false, true, true) && s2nmc::dead_row_copy(true, true, false),
          "fd: live rows unchanged");
}

static void t_fd_review()
{
    {
        const double R = 7000, R2 = R * R;
        std::vector<s2nmc::Pt> cs = {{0, 0}};
        struct P
        {
            uintptr_t k;
            double x;
        };
        std::vector<P> ps = {{1, 8000}, {2, 8100}, {3, 500}};
        auto run = [&](bool gate, std::unordered_set<uintptr_t> &got, std::unordered_set<uintptr_t> &picked) {
            s2nmc::FreshDead fd;
            fd.begin(0, 0);
            fd.end(0);
            fd.begin(1, 0);
            for (auto &p : ps)
                fd.seen(p.k, false, 1);
            std::vector<s2nmc::Item> items;
            std::unordered_set<uintptr_t> fdk;
            for (auto &p : ps)
            {
                bool inR = s2nmc::near2(cs, p.x, 0) <= R2;
                if (!(gate ? fd.dead_ok(p.k, 1, false, inR) : fd.dead_ok(p.k, 1, false)))
                    continue;
                got.insert(p.k);
                fdk.insert(p.k);
                items.push_back({p.k, p.x, 0});
            }
            fd.end(1);
            auto pk = s2nmc::pick(cs, items, R, 1.5, 8, {}, nullptr, &fdk);
            for (uintptr_t k : pk.all)
                picked.insert(k);
        };
        std::unordered_set<uintptr_t> g0, p0, g1, p1;
        run(false, g0, p0);
        run(true, g1, p1);
        CHECK(!g0.count(3) && !p0.count(1) && !p0.count(2),
              "fd review 1: ungated, never-alive corpses in R<d<=Rh take both slots and are never picked");
        CHECK(g1.count(3) && !g1.count(1) && !g1.count(2) && p1.count(3),
              "fd review 1: out-of-R corpses use no slot, the real fresh death is listed and picked");
    }
    {
        s2nmc::FreshDead fd;
        fd.begin(0, 0);
        fd.end(0);
        fd.begin(1, 0);
        for (uintptr_t k = 1; k <= 6; ++k)
            fd.seen(k, false, 1);
        int n = 0;
        for (uintptr_t k = 1; k <= 6; ++k)
            n += fd.dead_ok(k, 1, false);
        fd.end(1);
        CHECK(n == 0, "fd review 2: six corpses appearing in one scan (streaming) are not listed, got %d", n);
        fd.begin(2, 0);
        fd.seen(7, false, 2);
        CHECK(fd.dead_ok(7, 2, false), "fd review 2: one lone new corpse is still listed");
    }
    {
        s2nmc::FreshDead fd;
        fd.begin(0, 0);
        for (uintptr_t k = 1; k <= 3; ++k)
            fd.seen(k, true, 0);
        fd.end(0);
        fd.begin(1, 0);
        for (uintptr_t k = 1; k <= 3; ++k)
            fd.seen(k, false, 1);
        int n = 0;
        for (uintptr_t k = 1; k <= 3; ++k)
            n += fd.dead_ok(k, 1, false);
        CHECK(n == 2, "fd review 3: recently-alive path obeys the 2 per scan cap, got %d", n);
        fd.end(1);
        fd.begin(2, 0);
        for (uintptr_t k = 1; k <= 3; ++k)
            fd.seen(k, false, 2);
        CHECK(!fd.dead_ok(1, 2, false) && !fd.dead_ok(2, 2, false),
              "fd review 3: a dropped dead row does not come back under the same uid");
        CHECK(fd.dead_ok(3, 2, false), "fd review 3: the capped corpse is listed on the next scan");
    }
}

struct FdFull
{
    int sent[2] = {};
    int accepts = 0;
    size_t maxList = 0;
    bool aliveAll = true;
    bool late = false;
};

static FdFull fd_full(bool on, bool outCap = true)
{
    s2nmc::FreshDead fd;
    struct S
    {
        bool dead = false, fd = false;
        double deadAt = 0;
    };
    std::unordered_map<uintptr_t, S> sel;
    std::unordered_set<uintptr_t> prevSel;
    FdFull r;
    const double natdead = 30;
    for (double t = 0; t <= 40 + 1e-9; t += 1.0)
    {
        fd.begin(t, 0);
        std::vector<s2nmc::Item> items;
        std::unordered_set<uintptr_t> fdk;
        std::unordered_map<uintptr_t, bool> alive;
        for (int i = 0; i < 10; ++i)
        {
            uintptr_t k = 100 + i;
            bool al = !(i >= 8 && t >= 5.5);
            alive[k] = al;
            fd.seen(k, al, t);
            auto it = sel.find(k);
            bool listed = it != sel.end();
            bool fdr = on && listed && it->second.fd;
            if (!al && !listed)
            {
                if (!(on && fd.dead_ok(k, t, false)))
                    continue;
                fdr = true;
                ++r.accepts;
            }
            if (fdr)
                fdk.insert(k);
            items.push_back({k, 300.0 + 100.0 * i, 0});
        }
        fd.end(t);
        auto drop = [&](uintptr_t k) {
            auto it = sel.find(k);
            return it != sel.end() && it->second.dead && t - it->second.deadAt > natdead;
        };
        auto pk = s2nmc::pick({{0, 0}}, items, 7000, 1.0, 8, {prevSel}, drop, outCap ? &fdk : nullptr);
        std::unordered_map<uintptr_t, S> next;
        for (uintptr_t k : pk.all)
        {
            S s = sel.count(k) ? sel[k] : S{};
            if (!alive[k] && !s.dead)
            {
                s.dead = true;
                s.deadAt = t;
            }
            if (s.dead && t - s.deadAt > natdead)
                continue;
            if (fdk.count(k))
                s.fd = true;
            next[k] = s;
        }
        sel = std::move(next);
        prevSel.clear();
        for (uintptr_t k : pk.per[0])
            if (sel.count(k))
                prevSel.insert(k);
        r.maxList = std::max(r.maxList, prevSel.size());
        for (uintptr_t k = 100; k < 108; ++k)
            r.aliveAll = r.aliveAll && prevSel.count(k) > 0;
        for (int d = 0; d < 2; ++d)
            if (prevSel.count(108 + d))
            {
                ++r.sent[d];
                if (t >= 38)
                    r.late = true;
            }
    }
    return r;
}

static void t_fdfull()
{
    FdFull o = fd_full(false);
    CHECK(o.sent[0] == 0 && o.sent[1] == 0,
          "fdfull: s378 repro, old rule never sends the 2 far bandits that died off a full 8-row list (%d %d)",
          o.sent[0], o.sent[1]);
    FdFull c2 = fd_full(true, false);
    CHECK(c2.sent[0] == 0 && c2.sent[1] == 0 && c2.accepts == 2,
          "fdfull: s378 cb2 repro, natfd accepted inside the cap: never sent, accepted once and not re-accepted every "
          "second (%d %d acc=%d)",
          c2.sent[0], c2.sent[1], c2.accepts);
    FdFull n = fd_full(true);
    CHECK(n.sent[0] == 31 && n.sent[1] == 31,
          "fdfull: natfd sends both fresh corpses outside the cap from the first dead scan until natdead (%d %d)",
          n.sent[0], n.sent[1]);
    CHECK(n.accepts == 2, "fdfull: each fresh corpse is accepted once, not every second (%d)", n.accepts);
    CHECK(n.aliveAll && o.aliveAll, "fdfull: the 8 nearest alive bandits stay listed");
    CHECK(n.maxList == 10 && o.maxList == 8, "fdfull: list = 8 capped + 2 fresh dead (%zu, old %zu)", n.maxList,
          o.maxList);
    CHECK(!n.late, "fdfull: a corpse past natdead is not listed again");
    std::vector<s2nmc::Item> items;
    for (int i = 0; i < 12; ++i)
        items.push_back({(uintptr_t)(1 + i), 300.0 * i, 0});
    std::unordered_set<uintptr_t> none;
    auto a = s2nmc::pick({{0, 0}}, items, 7000, 1.0, 8, {}, nullptr);
    auto b = s2nmc::pick({{0, 0}}, items, 7000, 1.0, 8, {}, nullptr, &none);
    CHECK(a.all == b.all && a.all.size() == 8, "fdfull: an empty fresh set picks as before");
}

static void t_cpscale()
{
    CHECK(s2nmc::cli_gone(true, true, 1, 2, false),
          "cpscale: a record from an older snapshot not listed by the host is dropped");
    CHECK(!s2nmc::cli_gone(true, true, 1, 2, true), "cpscale: a uid the host lists by u token is kept");
    CHECK(!s2nmc::cli_gone(true, true, 2, 2, false), "cpscale: a record from the current snapshot is kept");
    CHECK(!s2nmc::cli_gone(true, false, 1, 2, false), "cpscale: no full snapshot yet, nothing dropped");
    CHECK(!s2nmc::cli_gone(false, true, 1, 2, false), "cpscale: natrhost off, nothing dropped");

    CHECK(s2nmc::hp_scale_tok("h4") == 10000 && s2nmc::hp_scale_tok("h2") == 100, "cpscale: h<n> token gives 10^n");
    CHECK(s2nmc::hp_scale_tok("r70") == 0 && s2nmc::hp_scale_tok("h7") == 0 && s2nmc::hp_scale_tok("h") == 0,
          "cpscale: non-scale tokens give 0");
    CHECK(s2nmc::hp_scale_of("r70;h4") == 10000 && s2nmc::hp_scale_of("h4") == 10000,
          "cpscale: header with h4 scales 10000");
    CHECK(s2nmc::hp_scale_of("r70") == 100 && s2nmc::hp_scale_of("") == 100,
          "cpscale: header without h token keeps percent scale 100");
    CHECK(std::fabs(s2nmc::r_tok("r70.5") - 70.5) < 1e-9 && s2nmc::r_tok("h4") == 0.0,
          "cpscale: r token parses the radius, others give 0");

    CHECK(s2nmc::hp_want(53, 10000, 10000) == 53 && s2nmc::hp_want(1, 10000, 10000) == 1,
          "cpscale: scale 10000 hp 53 -> 53, hp 1 -> 1");
    CHECK(s2nmc::hp_want(53, 100, 100) == 53, "cpscale: scale 100 percent 53 -> 53");
    CHECK(s2nmc::hp_pct(5300, 10000) == 53 && s2nmc::hp_pct(53, 100) == 53,
          "cpscale: hp_pct maps both scales back to percent");
    CHECK(s2nmc::hp_wire(50.f, 100.f, true) == 5000 && s2nmc::hp_wire(50.f, 100.f, false) == 50,
          "cpscale: hp_wire scaled and percent");
    CHECK(s2nmc::hp_wire(5.f, 0.f, true) == 0, "cpscale: hp_wire with no max health is 0");

    double g = 0;
    CHECK(std::fabs(s2nmc::radius_pick(true, 50, 1.2, 70, g) - 60) < 1e-9, "cpscale: online radius is r*k");
    CHECK(std::fabs(s2nmc::radius_pick(false, 0, 0, 70, g) - 60) < 1e-9,
          "cpscale: failed read keeps the last good radius");
    double never = 0;
    CHECK(std::fabs(s2nmc::radius_pick(false, 0, 0, 70, never) - 70) < 1e-9,
          "cpscale: failed read with no good radius falls back to natr 70");

    CHECK(!cgcmc::live_ok(50.f, 1.f) && !cgcmc::live_ok(500000.f, 1.f),
          "cpscale: live radius below 1000 or above 100000 is rejected");
    CHECK(!cgcmc::live_ok(5000.f, 3.f) && cgcmc::live_ok(5000.f, 1.5f),
          "cpscale: live factor outside 1..2 is rejected");

    s2nmc::Chunk c;
    c.ok = false;
    c.noData = true;
    c.uid = 42;
    std::vector<const s2nmc::Chunk *> ord{&c};
    int ls = 0;
    std::vector<int *> lookSent{&ls};
    s2nmc::ViewSt vs;
    s2nmc::LookCfg lc;
    s2nmc::Out st;
    std::string out = s2nmc::assemble("1", ord, lookSent, vs, lc, 0, std::string(), std::string(), st);
    CHECK(out == "#NN:t1;l42", "cpscale: a listed NPC with no readable location goes into its own l token, not u (%s)",
          out.c_str());
    out = s2nmc::assemble("1", ord, lookSent, vs, lc, 0, "u5,6", std::string(), st);
    CHECK(out == "#NN:t1;u5,6;l42", "cpscale: u keeps its own meaning next to the l token (%s)", out.c_str());
    out = s2nmc::assemble("1", ord, lookSent, vs, lc, 0, std::string(), std::string(), st, "h4");
    CHECK(out == "#NN:t1;h4;l42", "cpscale: h4 header rides along with a real token (%s)", out.c_str());
    s2nmc::Chunk d;
    d.ok = false;
    d.uid = 43;
    ord[0] = &d;
    out = s2nmc::assemble("1", ord, lookSent, vs, lc, 0, std::string(), std::string(), st);
    CHECK(out.empty(), "cpscale: a dropped chunk without noData is not sent (%s)", out.c_str());

    std::vector<const s2nmc::Chunk *> none0;
    std::vector<int *> noneL;
    CHECK(s2nmc::assemble("1", none0, noneL, vs, lc, 0, std::string(), std::string(), st, "h4").empty(),
          "cpscale: natrhost=0 with natcphp=1 and no rows sends no header-only packet");
    CHECK(s2nmc::assemble("1", none0, noneL, vs, lc, 0, std::string(), std::string(), st, "r70;h4") == "#NN:t1;r70;h4;",
          "cpscale: the r header alone still sends (old rule)");
    CHECK(s2nmc::assemble("1", none0, noneL, vs, lc, 0, std::string(), std::string(), st, "r70") == "#NN:t1;r70;",
          "cpscale: r only header sends as before");
    CHECK(s2nmc::assemble("1", none0, noneL, vs, lc, 0, std::string(), std::string(), st).empty(),
          "cpscale: no header no rows sends nothing");

    s2nmc::LostSeen seen;
    seen.add(5, 42);
    CHECK(seen.has(5, 42) && !seen.has(5, 43), "cpscale: lost uid of the current snapshot is listed");
    CHECK(!seen.has(6, 42), "cpscale: lost uid of an older snapshot is not listed in the current one");
    seen.add(6, 43);
    CHECK(seen.has(6, 43) && !seen.has(6, 42) && !seen.has(5, 42), "cpscale: a new snapshot drops the old lost uids");
    CHECK(s2nmc::cli_gone(true, true, 5, 6, seen.has(6, 42)),
          "cpscale: uid in an older no-location token, not the current one, is released at once");
    CHECK(!s2nmc::cli_gone(true, true, 5, 6, seen.has(6, 43)), "cpscale: uid in the current no-location token is kept");
    CHECK(s2nmc::lost_tok("").empty() && s2nmc::lost_tok("4,5") == "l4,5", "cpscale: l token letter");
}

static void t_far()
{
    const double live = 10070, dead = 4500;
    CHECK(s2nmc::far_keep_r(false, live, dead) == live * 0.9,
          "far: a live copy is made inside 0.9 x the A-Life radius");
    CHECK(s2nmc::far_keep_r(true, live, dead) == dead, "far: a corpse copy is made inside natfardead");
    CHECK(s2nmc::far_out(true, 8006, s2nmc::far_keep_r(true, live, dead)),
          "far: a corpse 80 m from the client player is out of range (pair 2 uid 3203)");
    CHECK(s2nmc::far_out(true, 11093, s2nmc::far_keep_r(false, live, dead)),
          "far: a live copy 110 m away is out of range (uid 3215)");
    CHECK(!s2nmc::far_out(true, 500, s2nmc::far_keep_r(true, live, dead)), "far: a corpse 5 m away is in range");
    CHECK(!s2nmc::far_out(true, 4500, dead), "far: on the radius still counts as in range");
    CHECK(!s2nmc::far_out(true, -1, dead), "far: unknown player position never blocks");
    CHECK(!s2nmc::far_out(false, 11093, dead), "far: natfar=0 old rule, nothing is out of range");
    CHECK(s2nmc::dead_row_copy(true, false, s2nmc::far_had_body(true, true, true)),
          "far: a dead row whose copy was lost far away is copied again");
    CHECK(!s2nmc::dead_row_copy(true, false, s2nmc::far_had_body(true, true, false)),
          "far: a dead row whose copy was lost near is not copied again (natlostfix rule kept)");
    CHECK(!s2nmc::dead_row_copy(true, false, s2nmc::far_had_body(false, true, true)),
          "far: natfar=0 keeps the old dead row rule");
    CHECK(s2nmc::dead_row_copy(true, false, s2nmc::far_had_body(true, false, false)),
          "far: a dead row that never had a copy is copied (natfd)");
    CHECK(s2nmc::host_dead_row(true, true, 300, 30),
          "far: the host keeps listing a corpse past natdead while its actor exists");
    CHECK(!s2nmc::host_dead_row(false, true, 31, 30), "far: natfar=0 host drops a corpse after natdead");
    CHECK(s2nmc::host_dead_row(false, true, 30, 30) && s2nmc::host_dead_row(false, false, 1e9, 30),
          "far: inside natdead or alive, listed as before");
    struct Row
    {
        bool dead;
        double deadAt;
    };
    std::unordered_map<uintptr_t, Row> rows = {{1, {true, 100}}, {2, {false, 0}}, {3, {true, 125}}};
    std::vector<s2nmc::Item> items = {{1, 600, 0}, {2, 300, 0}, {3, 900, 0}};
    double now = 131;
    for (int on = 0; on <= 1; ++on)
    {
        auto drop = [&](uintptr_t k) {
            auto it = rows.find(k);
            return it != rows.end() && s2nmc::host_row_drop(on != 0, it->second.dead, now - it->second.deadAt, 30);
        };
        auto pk = s2nmc::pick({{0, 0}}, items, 7000, 1.0, 8, {}, drop);
        std::unordered_set<uintptr_t> got(pk.all.begin(), pk.all.end());
        if (on)
            CHECK(got.size() == 3 && got.count(1), "far: natfar=1 the mc pick keeps a corpse listed 31 s after death "
                                                   "(pair 2 uid 3154 was dropped at 30 s by the mc drop rule)");
        else
            CHECK(got.size() == 2 && !got.count(1) && got.count(3),
                  "far: natfar=0 the mc pick drops a corpse after natdead and keeps one inside it");
    }
}

static void t_deadall()
{
    std::vector<FdPawn> old = {{9, -100, -50, 400, 0, false}};
    CHECK(fd_listed(true, old, 9, 5, {}, true),
          "deadall: a corpse present at the first scan (hot reload, save load) is listed");
    CHECK(!fd_listed(true, old, 9, 5, {}, false), "deadall: natdeadall=0 keeps the old rule");
    std::vector<FdPawn> walk = {{13, -100, -50, 9000, 0, false}};
    CHECK(fd_listed(true, walk, 13, 6, {{0, 0}, {2.0, 2500}}, true), "deadall: an old corpse walked up to is listed");
    std::vector<FdPawn> tele = {{14, 2.6, -50, 50400, 0, false}};
    CHECK(fd_listed(true, tele, 14, 6, {{0, 0}, {3.0, 50000}}, true),
          "deadall: corpses around a teleport target are listed");
    std::vector<FdPawn> quest = {{11, -100, -50, 400, 0, true}};
    CHECK(!fd_listed(true, quest, 11, 5, {}, true), "deadall: a quest body is still excluded");
    std::vector<FdPawn> outR = {{15, -100, -50, 9000, 0, false}};
    CHECK(!fd_listed(true, outR, 15, 5, {}, true), "deadall: a corpse outside R is not listed");
    {
        s2nmc::FreshDead fd;
        fd.all = true;
        std::unordered_set<uintptr_t> listed;
        int perScan[12] = {};
        for (int t = 0; t < 12; ++t)
        {
            fd.begin(t, 0);
            for (uintptr_t k = 1; k <= 20; ++k)
                fd.seen(k, false, t);
            for (uintptr_t k = 1; k <= 20; ++k)
                if (!listed.count(k) && fd.dead_ok(k, t, false))
                {
                    listed.insert(k);
                    ++perScan[t];
                }
            fd.end(t);
        }
        bool two = true;
        for (int t = 0; t < 10; ++t)
            two = two && perScan[t] == 2;
        CHECK(two && perScan[10] == 0 && listed.size() == 20 && fd.nAll == 20,
              "deadall: 20 old corpses are listed 2 per scan, all 20 after 10 scans (scan0=%d scan9=%d total=%zu "
              "nAll=%d)",
              perScan[0], perScan[9], listed.size(), fd.nAll);
    }
    {
        s2nmc::FreshDead fd;
        fd.all = true;
        fd.begin(0, 0);
        fd.seen(1, false, 0);
        CHECK(fd.dead_ok(1, 0, false), "deadall: accepted on the first scan");
        fd.end(0);
        fd.begin(1, 0);
        fd.seen(1, false, 1);
        CHECK(!fd.dead_ok(1, 1, false), "deadall: a dropped dead row does not come back (held rule kept)");
        fd.end(1);
        fd.left(1, false);
        fd.begin(2, 0);
        fd.seen(1, false, 2);
        CHECK(fd.dead_ok(1, 2, false),
              "deadall: a corpse whose row left the list (every player walked away) is listed again on return");
        fd.end(2);
        fd.left(1, true);
        fd.begin(3, 0);
        fd.seen(1, false, 3);
        CHECK(!fd.dead_ok(1, 3, false),
              "deadall: a corpse row aged out by natdead (natfar=0) stays out, no 30 s flapping");
        fd.end(3);
    }
    {
        s2nmc::FreshDead fd;
        fd.all = true;
        fd.begin(0, 0);
        fd.seen(5, true, 0);
        fd.end(0);
        fd.left(5, true);
        fd.begin(40, 0);
        fd.seen(5, false, 40);
        CHECK(!fd.dead_ok(5, 40, false),
              "deadall: a row listed alive that died and aged out (natfar=0) is not listed again (no flapping)");
        fd.end(40);
    }
    {
        s2nmc::FreshDead fd;
        fd.begin(0, 0);
        fd.seen(1, true, 0);
        CHECK(fd.dead_ok(1, 0.5, false), "deadall off: a fresh death is listed");
        fd.end(0);
        fd.left(1, false);
        CHECK(fd.held.count(1) == 1, "deadall off: leaving the list keeps the old held rule");
    }
    {
        std::vector<s2nmc::Pt> cs = {{0, 0}, {3000, 0}};
        std::vector<s2nmc::Item> items = {{1, 1500, 0}};
        std::unordered_set<uintptr_t> fdk = {1};
        auto pk = s2nmc::pick(cs, items, 7000, 1.0, 8, {}, nullptr, &fdk);
        CHECK(pk.per.size() == 2 && pk.per[0].size() == 1 && pk.per[1].size() == 1 && pk.all.size() == 1,
              "deadall: an fd row reaches both player views (late join, 5 players)");
    }
}

static void t_hotdead()
{
    CHECK(s2nmc::hot_dead_hand(true, true, 2, true),
          "hotdead: a dead spawned copy with a body is handed to the next generation");
    CHECK(!s2nmc::hot_dead_hand(false, true, 2, true), "hotdead: nathotkeep=0 hands nothing over");
    CHECK(!s2nmc::hot_dead_hand(true, false, 2, true), "hotdead: a live copy is never handed over");
    CHECK(!s2nmc::hot_dead_hand(true, true, 1, true), "hotdead: an adopted local body is never handed over");
    CHECK(!s2nmc::hot_dead_hand(true, true, 2, false), "hotdead: a copy whose body is gone is not handed over");
    std::vector<s2nmc::HotDead> v = {{10, 2011, 47297, 5, 0x22703087220ull}, {11, 2012, 1, 2, 16}};
    std::string s = s2nmc::hot_dead_pack(v);
    auto u = s2nmc::hot_dead_unpack(s);
    bool same = u.size() == 2;
    for (size_t i = 0; same && i < u.size(); ++i)
        same = u[i].uid == v[i].uid && u[i].luid == v[i].luid && u[i].idx == v[i].idx && u[i].serial == v[i].serial &&
               u[i].raw == v[i].raw;
    CHECK(same, "hotdead: pack then unpack keeps uid, uid_local, index, serial and address (n=%zu)", u.size());
    auto bad = s2nmc::hot_dead_unpack("v1\nbad line\n10\t2011\t1\t2\t16\n\n7\t8\tx\t1\t2");
    CHECK(bad.size() == 1 && bad[0].uid == 10 && bad[0].raw == 16,
          "hotdead: a malformed line is dropped, a good one kept (n=%zu)", bad.size());
    CHECK(s2nmc::hot_dead_unpack("").empty() && s2nmc::hot_dead_unpack("v2\n1\t2\t3\t4\t5").empty(),
          "hotdead: empty or unknown version gives nothing");
    std::unordered_map<int32_t, s2nmc::HotDead> m;
    for (auto &h : u)
        m[h.uid] = h;
    CHECK(s2nmc::hot_dead_due(true, 100.0, 100.0 + 29.0) == false && s2nmc::hot_dead_due(true, 100.0, 100.0 + 31.0),
          "hotdead: a kept body whose row never came is discarded after 30 s");
    CHECK(!s2nmc::hot_dead_due(false, 100.0, 200.0), "hotdead: nothing to discard when nothing was taken");
}

static void t_deadkeep()
{
    std::vector<std::pair<bool, uint64_t>> v = {{true, 5}, {false, 6}, {true, 7}, {true, 0}};
    std::vector<uint64_t> out;
    int n = s2nmc::dead_keep(true, v, out);
    CHECK(n == 2 && out.size() == 2 && out[0] == 5 && out[1] == 7,
          "deadkeep: only dead copies with a body join the stock-cleanup keep list (n=%d)", n);
    out.clear();
    CHECK(s2nmc::dead_keep(false, v, out) == 0 && out.empty(), "deadkeep: natdeadkeep=0 adds nothing");
}

static void t_deadpos()
{
    CHECK(s2nmc::pick_garbage(true, false) && s2nmc::pick_garbage(false, true) && !s2nmc::pick_garbage(false, false),
          "deadpos: a Garbage or Unreachable local actor is no local body (B1 re-copy refused at client.log:3384)");
    CHECK(s2nmc::dead_corpse_ok(true, 100, 88) && s2nmc::dead_corpse_ok(true, 154, 88),
          "deadpos: a corpse within 1.75 x 88 cm (154 cm) stays");
    CHECK(!s2nmc::dead_corpse_ok(true, 155, 88) && !s2nmc::dead_corpse_ok(true, 3500, 88),
          "deadpos: a corpse farther than 1.75 x half-height is re-made at the host corpse (B5)");
    CHECK(s2nmc::dead_corpse_ok(false, 3500, 88), "deadpos: natdeadpos=0 keeps the old rule");
    CHECK(s2nmc::dead_corpse_ok(true, 300, 50, true) && !s2nmc::dead_corpse_ok(true, 301, 50, true),
          "deadpos: mutant corpse gets max(300, 3*hh) floor (300 cm when hh=50)");
    CHECK(s2nmc::dead_corpse_ok(true, 360, 120, true) && !s2nmc::dead_corpse_ok(true, 361, 120, true),
          "deadpos: tall mutant corpse uses 3*hh (360 cm when hh=120)");
    CHECK(!s2nmc::released_dead_visible(3, true) && !s2nmc::released_dead_visible(4, true) &&
              s2nmc::released_dead_visible(4, false),
          "deadpos: a released dead b162/b169 copy is hidden, a live one stays visible");
    s2nmc::Pt a{10, 20}, p{15, 25};
    CHECK(s2nmc::dead_row_pos(true, a, p, true).x == 15 && s2nmc::dead_row_pos(true, a, p, false).x == 10 &&
              s2nmc::dead_row_pos(false, a, p, true).x == 10,
          "deadpos: a dead row carries the pelvis, a live row the actor");
}

static void t_l1_rows()
{
    CHECK(s2nmc::stale_dead_for_live_host(true, false), "l1: host-live/native-dead is the stale corpse case");
    CHECK(!s2nmc::stale_dead_for_live_host(true, true), "l1: a live local body is adopted, not hidden as stale");
    CHECK(!s2nmc::stale_dead_for_live_host(false, false),
          "l1: host-dead/local-dead keeps the native corpse with its loot");
    std::vector<s2nmc::HostRowKey> rows = {
        {2899, false, 50}, // native corpse first
        {2900, true, 500}, // unrelated live
        {2899, true, 900}, // live copy of 2899, farther but alive
        {2899, false, 10}, // nearest corpse, still loses to alive
        {0, false, 1},     // no host uid: never deduped
        {0, true, 2},
    };
    auto keep = s2nmc::unique_host_rows(rows);
    CHECK(keep.size() == 4 && keep[0] == 1 && keep[1] == 2 && keep[2] == 4 && keep[3] == 5,
          "l1: one row per host uid, the live row wins over the native corpse (n=%zu)", keep.size());
    std::vector<s2nmc::HostRowKey> only_dead = {{77, false, 30}, {77, false, 10}};
    auto kd = s2nmc::unique_host_rows(only_dead);
    CHECK(kd.size() == 1 && kd[0] == 1, "l1: among dead duplicates the nearest row is kept");
}

static void t_zomb_fake()
{
    CHECK(s2nmc::zomb_fake_early_kill(false, true, 2.0, true),
          "zomb_fake: early kill fires when fake kill never downed the zombie after 2s");
    CHECK(!s2nmc::zomb_fake_early_kill(true, true, 2.0, true),
          "zomb_fake: once zombFakeDown latched, early local stand-up is NOT perma-killed");
    CHECK(!s2nmc::zomb_fake_early_kill(true, true, 5.0, true),
          "zomb_fake: zombFakeDown protects recovering zombie past 5s");
    CHECK(!s2nmc::zomb_fake_early_kill(false, false, 3.0, true), "zomb_fake: requires hostZombFake flag");
    CHECK(!s2nmc::zomb_fake_early_kill(false, true, 1.99, true), "zomb_fake: requires deadAge >= 2.0s");
    CHECK(!s2nmc::zomb_fake_early_kill(false, true, 2.5, false), "zomb_fake: requires localAlive");
}

static void t_nl_name()
{
    const std::string raw = "Sidorovich;@#|\xD0\x9A\xD0\xBE\xD0\xBB\xD1\x8F";
    const std::string hex = s2nmc::encode_nl_name(raw);
    CHECK(!hex.empty() && hex.find_first_of(";|#@") == std::string::npos,
          "nl_name: hex encoding strips wire delimiters");
    CHECK(s2nmc::decode_nl_name(hex) == raw, "nl_name: decode restores exact UTF-8 + delimiter text");
    CHECK(s2nmc::decode_nl_name("") == "" && s2nmc::decode_nl_name("abc") == "" && s2nmc::decode_nl_name("zz") == "",
          "nl_name: invalid/odd/empty hex returns empty");
}

static void t_dead_swap()
{
    CHECK(s2nmc::allow_dead_swap(0, false, false, true), "dead_swap: clean corpse in range is swapped");
    CHECK(!s2nmc::allow_dead_swap(1, false, false, true), "dead_swap: a remade corpse (deadRm>0) is never swapped");
    CHECK(!s2nmc::allow_dead_swap(0, true, false, true), "dead_swap: a corpse we hid is not swapped");
    CHECK(!s2nmc::allow_dead_swap(0, false, true, true), "dead_swap: a natively hidden corpse is not swapped");
    CHECK(!s2nmc::allow_dead_swap(0, false, false, false), "dead_swap: a corpse outside the death spot is not swapped");
}

static std::string read_repo_text(const char *rel)
{
    for (const char *prefix : {"", "../../", "../../../"})
    {
        std::ifstream f(std::string(prefix) + rel, std::ios::binary);
        if (f)
        {
            std::ostringstream ss;
            ss << f.rdbuf();
            return ss.str();
        }
    }
    return {};
}

static s2n_nd::DRaw make_nd_raw(uint32_t atk, float dmg, uint32_t bi = 0, uint8_t ty = 1, uint8_t src = 2)
{
    s2n_nd::DRaw r{};
    r.atk = atk;
    r.f[0] = dmg;
    r.f[1] = 1.0f;
    r.bi = bi;
    r.bn = 0;
    r.ty = ty;
    r.src = src;
    return r;
}

// The host player's attacker id is the entity id of the host pawn, and a payload
// carries the attacker at the offset the hook decodes. Builds both from byte
// buffers the way the engine lays them out and runs the filter on the result.
static void t_nd_host_id()
{
    alignas(8) uint8_t hostCore[0x40]{};
    alignas(8) uint8_t npcCore[0x40]{};
    const uint32_t hostEnt = 0x7d1u, npcEnt = 0xa4cu;
    std::memcpy(hostCore + s2n::off::kObjEntId, &hostEnt, sizeof hostEnt);
    std::memcpy(npcCore + s2n::off::kObjEntId, &npcEnt, sizeof npcEnt);
    const uint32_t hostId = s2n_nd::ent_id_of_core(hostCore);
    CHECK(hostId == hostEnt && s2n_nd::host_id_usable(hostId), "nd: host id is the host pawn entity id");

    auto payload = [](uint32_t atk, uint8_t ty, uint8_t src) {
        alignas(8) uint8_t p[0x80]{};
        const float dmg = 12.5f;
        std::memcpy(p, &dmg, sizeof dmg);
        std::memcpy(p + s2n::off::kDdAtk, &atk, sizeof atk);
        p[s2n::off::kDdType] = ty;
        p[s2n::off::kDdSrc] = src;
        s2n_nd::DRaw r{};
        s2n_nd::dd_decode(p, r);
        return r;
    };
    const s2n_nd::DRaw own = payload(s2n_nd::ent_id_of_core(hostCore), 6, 2);
    CHECK(own.atk == hostEnt && own.f[0] == 12.5f && own.ty == 6 && own.src == 2,
          "nd: payload decodes atk/dmg/type/src");
    CHECK(s2n_nd::dd_keep_hit(own, hostId) == s2n_nd::DropReason::host_shot,
          "nd: a host-pawn hit is dropped as host_shot");
    const s2n_nd::DRaw npc = payload(s2n_nd::ent_id_of_core(npcCore), 6, 2);
    CHECK(s2n_nd::dd_keep_hit(npc, hostId) == s2n_nd::DropReason::keep, "nd: an NPC hit on the joiner body is kept");
    CHECK(s2n_nd::dd_keep_hit(payload(0x8000001u, 6, 2), hostId) == s2n_nd::DropReason::no_atk,
          "nd: an environmental hit is dropped as no_atk");
    // A stale or unreadable host id never matches a real attacker: the hit is kept, which is why the id state is
    // logged.
    CHECK(s2n_nd::dd_keep_hit(own, 0x1u) == s2n_nd::DropReason::keep, "nd: a stale host id lets the host hit through");
    CHECK(!s2n_nd::host_id_usable(0u) && !s2n_nd::host_id_usable(s2n_nd::kInvalidId) &&
              !s2n_nd::host_id_usable(s2n_nd::kNoAtkMin),
          "nd: zero, unreadable and out-of-range ids cannot identify the host");
    CHECK(std::strcmp(s2n_nd::host_id_state(hostId), "ok") == 0 &&
              std::strcmp(s2n_nd::host_id_state(s2n_nd::kInvalidId), "unreadable") == 0 &&
              std::strcmp(s2n_nd::host_id_state(0u), "zero") == 0,
          "nd: host id state names");
}

static void t_nd_per_view()
{
    static_assert(alignof(s2n_nd::DdViewQ) >= 64, "DdViewQ must be cache-line isolated");
    static_assert(std::is_trivially_copyable_v<s2n_nd::DHitPod>, "DHitPod must stay POD");

    // 1. Filter semantics (no friend/foe filter; drop environmental/host/bleed only).
    CHECK(s2n_nd::dd_keep_hit(make_nd_raw(0x8000000u, 10.f), 100u) == s2n_nd::DropReason::no_atk,
          "nd: atk >= 0x8000000 dropped as no_atk");
    CHECK(s2n_nd::dd_keep_hit(make_nd_raw(100u, 10.f), 100u) == s2n_nd::DropReason::host_shot,
          "nd: host player atk dropped as host_shot");
    CHECK(s2n_nd::dd_keep_hit(make_nd_raw(200u, 10.f, 0, 10, 2), 100u) == s2n_nd::DropReason::bleed,
          "nd: ty==10 dropped as bleed");
    CHECK(s2n_nd::dd_keep_hit(make_nd_raw(200u, 10.f, 0, 1, 19), 100u) == s2n_nd::DropReason::bleed,
          "nd: src==19 dropped as bleed");
    CHECK(s2n_nd::dd_keep_hit(make_nd_raw(200u, 10.f), 100u) == s2n_nd::DropReason::keep,
          "nd: valid NPC attacker kept");
    CHECK(s2n_nd::dd_keep_hit(make_nd_raw(200u, 10.f), 0xFFFFFFFFu) == s2n_nd::DropReason::keep,
          "nd: valid NPC attacker kept even if host player id SEH fallback is 0xFFFFFFFF");

    // 2. 4-view isolation + per-view send_ok gating (view 0 blocked must NOT clear views 1..3).
    s2n_nd::State st{};
    const uintptr_t tgts[s2n_nd::kViews] = {0x100010, 0x200020, 0x300030, 0x400040};
    const uint32_t ids[s2n_nd::kViews] = {11u, 22u, 33u, 44u};
    const uintptr_t pups[s2n_nd::kViews] = {0x500010, 0x500020, 0x500030, 0x500040};
    st.publish_views(tgts, ids, pups, 1000u);

    int boneResolves = 0;
    for (int v = 0; v < s2n_nd::kViews; ++v)
    {
        uint32_t expId = 0;
        int mv = st.match_target(tgts[v], 1010u, expId);
        CHECK(mv == v && expId == ids[v], "nd: match_target routes view %d with matching id", v);
        CHECK(st.match_puppet(pups[v]), "nd: match_puppet sees view %d puppet", v);
        CHECK(st.push_hit(v, make_nd_raw(500u + static_cast<uint32_t>(v), 10.f + static_cast<float>(v) * 5.f, 7u),
                          10000 + v, 1010u),
              "nd: cold-start push_hit succeeds on view %d before first drain", v);
    }
    CHECK(boneResolves == 0, "nd: zero bone resolution during hook push");

    bool okV[s2n_nd::kViews] = {false, true, true, true};
    int newHits[s2n_nd::kViews] = {};
    std::string wire[s2n_nd::kViews];
    for (int v = 0; v < s2n_nd::kViews; ++v)
    {
        uint32_t sentN = 0;
        wire[v] = s2n_nd::emit_host_nd(
            st, v, 10100, 1020u, 1000, true, [&](int vv) { return okV[vv]; },
            [&](uint32_t) {
                ++boneResolves;
                return std::string("jnt_head;bad");
            },
            [&](const s2n_nd::DHitPod &, const std::string &) { ++newHits[v]; }, &sentN);
    }
    CHECK(wire[0].empty() && newHits[0] == 0, "nd: view 0 sendOk=false suppresses and clears view 0");
    for (int v = 1; v < s2n_nd::kViews; ++v)
    {
        CHECK(wire[v].rfind("#ND:1,", 0) == 0 && wire[v].find(",jnt_headbad") != std::string::npos && newHits[v] == 1,
              "nd: view %d emits isolated #ND even while view 0 is suppressed (%s)", v, wire[v].c_str());
    }
    CHECK(boneResolves == 3, "nd: lazy bone resolution runs on GT only for emitted views (%d)", boneResolves);

    // Re-draining within keepMs resends wire text without re-firing onNewHit.
    int dupNew = 0;
    std::string resend1 = s2n_nd::emit_host_nd(
        st, 1, 10500, 1500u, 1000, true, [](int) { return true; }, [](uint32_t) { return std::string("head"); },
        [&](const s2n_nd::DHitPod &, const std::string &) { ++dupNew; });
    CHECK(!resend1.empty() && dupNew == 0, "nd: resend within natdwin preserves payload without double logging");

    // Draining past keepMs prunes expired hits.
    std::string expired1 = s2n_nd::emit_host_nd(
        st, 1, 12000, 2000u, 1000, true, [](int) { return true; }, [](uint32_t) { return std::string("head"); },
        [](const s2n_nd::DHitPod &, const std::string &) {});
    CHECK(expired1.empty(), "nd: hits older than natdwin are pruned");

    // 3. Cross-thread clock skew (nowMs < atMs and nowMs < sendAtMs) must never underflow/drop.
    uint32_t skewId = 0;
    CHECK(st.match_target(tgts[2], 999u, skewId) == 2 && skewId == ids[2],
          "nd: match_target handles cross-thread nowMs < atMs without unsigned underflow");
    CHECK(st.push_hit(2, make_nd_raw(555u, 12.f), 10200, 999u),
          "nd: push_hit handles cross-thread tickMs < sendAtMs without unsigned underflow");
    // Stale target snapshot (>= kFreshMs) is rejected.
    CHECK(st.match_target(tgts[2], 1000u + s2n_nd::kFreshMs, skewId) == -1,
          "nd: stale target snapshot >= kFreshMs rejected");

    // 4. Idle timeout drop (> kIdleMs) and recovery on next drain.
    CHECK(!st.push_hit(2, make_nd_raw(556u, 12.f), 20000, 1020u + s2n_nd::kIdleMs + 1u),
          "nd: hit dropped when consumer idle > kIdleMs");
    CHECK(st.views[2].idleDrops.load(std::memory_order_relaxed) == 1u, "nd: idleDrops increments on idle drop");
    (void)s2n_nd::emit_host_nd(
        st, 2, 20500, 7000u, 1000, true, [](int) { return true; }, [](uint32_t) { return std::string("None"); },
        [](const s2n_nd::DHitPod &, const std::string &) {});
    CHECK(st.push_hit(2, make_nd_raw(557u, 15.f), 20600, 7050u),
          "nd: push_hit recovers once drain_view refreshes sendAtMs");

    // 5. Fixed 32-slot ring wraparound (40 pushes -> FIFO seq 9..40, overflowDrops == 8).
    st.reset_view(3);
    st.publish_views(tgts, ids, pups, 8000u);
    for (int i = 1; i <= 40; ++i)
        CHECK(st.push_hit(3, make_nd_raw(600u, static_cast<float>(i)), 30000 + i, 8010u),
              "nd: ring push %d succeeds on view 3", i);
    CHECK(st.views[3].overflowDrops.load(std::memory_order_relaxed) == 8u,
          "nd: 40 pushes into 32-slot ring records overflowDrops == 8");
    s2n_nd::DHitPod drained[s2n_nd::kQCap]{};
    uint8_t newly[s2n_nd::kQCap]{};
    uint32_t dn = st.drain_view(3, 30100, 8020u, 1000, true, drained, newly);
    bool fifoOk = (dn == s2n_nd::kQCap);
    for (uint32_t i = 0; i < dn; ++i)
        fifoOk =
            fifoOk && (drained[i].seq == static_cast<int>(i + 9u)) && (drained[i].r.f[0] == static_cast<float>(i + 9u));
    CHECK(fifoOk, "nd: wrapped 32-slot ring preserves FIFO order of newest hits (seq 9..40)");
    double sumKept = 0.0;
    uint64_t ov = 0, id = 0;
    st.take_stats(sumKept, ov, id);
    CHECK(ov == 8u && id == 1u && sumKept > 0.0, "nd: take_stats aggregates overflowDrops=%llu idleDrops=%llu",
          (unsigned long long)ov, (unsigned long long)id);

    // 6. Disconnect wipe: reset_view(1) clears queue/seq/sendAtMs and nulls tgt[1] without touching others.
    (void)s2n_nd::emit_host_nd(
        st, 1, 30900, 8025u, 1000, true, [](int) { return true; }, [](uint32_t) { return std::string("None"); },
        [](const s2n_nd::DHitPod &, const std::string &) {});
    CHECK(st.push_hit(1, make_nd_raw(701u, 20.f), 31000, 8030u), "nd: view 1 queued before reset");
    CHECK(st.push_hit(2, make_nd_raw(702u, 20.f), 31000, 8030u), "nd: view 2 queued before view 1 reset");
    st.reset_view(1);
    uint32_t afterId = 0;
    CHECK(st.match_target(tgts[1], 8040u, afterId) == -1, "nd: reset_view(1) nulls tgt[1] in published ring");
    CHECK(st.match_target(tgts[2], 8040u, afterId) == 2, "nd: reset_view(1) leaves view 2 target intact");
    CHECK(st.views[1].sendAtMs.load(std::memory_order_acquire) == 0u && st.views[1].count == 0u && st.views[1].seq == 0,
          "nd: reset_view(1) zeroes queue, seq, and sendAtMs");
    CHECK(!st.push_hit(1, make_nd_raw(703u, 10.f), 31010, 8040u),
          "nd: push_hit rejects view 1 while reset (sendAtMs == 0)");

    // 7. 1v1 mode publishes view 0 only and clears views 1..3; reset_all clears everything.
    st.reset_all();
    st.publish_1v1(tgts[0], ids[0], pups[0], 9000u);
    CHECK(st.match_target(tgts[0], 9010u, afterId) == 0 && afterId == ids[0], "nd: 1v1 publishes view 0");
    CHECK(st.match_target(tgts[2], 9010u, afterId) == -1, "nd: 1v1 clears non-zero views");
    CHECK(st.push_hit(0, make_nd_raw(710u, 33.f), 32000, 9010u), "nd: 1v1 hit queues on view 0");
    const std::string wire1v1 = s2n_nd::emit_host_nd(
        st, 0, 32010, 9020u, 1000, true, [](int) { return true; }, [](uint32_t) { return std::string("None"); },
        [](const s2n_nd::DHitPod &, const std::string &) {});
    CHECK(wire1v1.rfind("#ND:1,", 0) == 0, "nd: 1v1 emit_host_nd(0) produces wire payload");
    st.reset_all();
    CHECK(st.match_target(tgts[0], 9020u, afterId) == -1 && st.views[0].sendAtMs.load(std::memory_order_acquire) == 0u,
          "nd: reset_all clears all views and target ring");

    // 8. Offset centralization and production wiring contracts (mc_tags.tsv, s2x_nat.cpp, s2n_nat_host.cpp, hooks).
    CHECK(s2n::off::kObjData == 0x650 && s2n::off::kObjEntId == 0x10 && s2n::off::kGlobPlayerId == 0x9eda140 &&
              s2n::off::kDdAtk == 0x20 && s2n::off::kDdBoneIdx == 0x40 && s2n::off::kDdBoneNum == 0x44 &&
              s2n::off::kDdVec == 0x48 && s2n::off::kDdType == 0x78 && s2n::off::kDdSrc == 0x79 &&
              s2n::off::kDdB7a == 0x7a && s2n::off::kDdB7b == 0x7b,
          "nd: centralized offsets match game layout");

    const std::string mcTags = read_repo_text("data/mc_tags.tsv");
    CHECK(!mcTags.empty() && mcTags.find("sND\tsrule\ts\tper_client_target_view") != std::string::npos &&
              mcTags.find("sND\tsrule\ts\tview0_target_only") == std::string::npos,
          "nd: data/mc_tags.tsv sND srule updated to per_client_target_view");

    const std::string s2xNat = read_repo_text("src/s2x_nat.cpp");
    CHECK(!s2xNat.empty() &&
              s2xNat.find("own_tag_view(Mod::x0, \"ND\", [](int v) { return host_nd_out(v); })") != std::string::npos &&
              s2xNat.find("s2x_nd_send_ok_view(int v)") != std::string::npos,
          "nd: src/s2x_nat.cpp routes own_tag_view(ND) to host_nd_out(v) and defines s2x_nd_send_ok_view");

    const std::string natHost = read_repo_text("src/s2n_nat_host.cpp");
    size_t updViewsCount = 0;
    for (size_t pos = 0; (pos = natHost.find("dmg_update_views(", pos)) != std::string::npos; pos += 17)
        ++updViewsCount;
    CHECK(!natHost.empty() && natHost.find("s2x_nd_send_ok_view(vv)") != std::string::npos &&
              natHost.find("s2x_nd_send_ok()") == std::string::npos && updViewsCount >= 2 &&
              natHost.find("dmg_reset_view(v)") != std::string::npos &&
              natHost.find("dmg_reset_all()") != std::string::npos,
          "nd: src/s2n_nat_host.cpp wires per-view send_ok, both MC dmg_update_views, reset_view, and reset_all");

    const std::string natHooks = read_repo_text("src/s2n_nat_hooks.cpp");
    CHECK(!natHooks.empty() && natHooks.find("0x9eda140") == std::string::npos &&
              natHooks.find("rd_val(b + s2n::off::kGlobPlayerId, v)") != std::string::npos &&
              natHooks.find("volatile uintptr_t g_ddTgt") == std::string::npos,
          "nd: src/s2n_nat_hooks.cpp uses centralized kGlobPlayerId under rd_val SEH and lock-free g_dd");
}

static void t_client_hardening()
{
    // 1. SpawnWaitGuard: normal skip, localPawn bit-0 auto-disable, bHidden canary, 3-scan fail-open.
    CHECK(s2n::off::kActorSpawnBitOff == 0x5c && s2n::off::kActorSpawnBitMask == 0x01,
          "spawnwait: centralized AActor spawn bit offset & mask");
    {
        s2n_cli::SpawnWaitGuard g;
        CHECK(g.should_skip(true, false) && !g.should_skip(true, true) && !g.should_skip(false, false),
              "spawnwait: skips unspawned actors only when flag on");
        CHECK(!g.check_bhidden_canary(true, 0x5c), "spawnwait: valid bHidden canary keeps guard active");
        CHECK(!g.check_local_pawn(true, true), "spawnwait: live localPawn bit=1 keeps guard active");
        CHECK(g.check_local_pawn(true, false) && g.disabled && !g.should_skip(true, false),
              "spawnwait: live localPawn bit=0 auto-disables guard");

        g.reset();
        CHECK(g.check_bhidden_canary(true, -1) && g.disabled, "spawnwait: missing bHidden canary fails open");

        g.reset();
        CHECK(!g.note_scan(true, 7, 7), "spawnwait: <8 pawns does not trigger all-skip streak");
        CHECK(!g.note_scan(true, 8, 8), "spawnwait: streak 1/3 stays active");
        CHECK(!g.note_scan(true, 10, 10), "spawnwait: streak 2/3 stays active");
        CHECK(!g.note_scan(true, 10, 9), "spawnwait: non-total skip resets streak");
        CHECK(!g.note_scan(true, 8, 8) && !g.note_scan(true, 8, 8), "spawnwait: rebuild streak 2/3");
        CHECK(g.note_scan(true, 8, 8) && g.disabled && !g.should_skip(true, false),
              "spawnwait: 3 consecutive >=8 all-skip scans fail open");
    }

    // 2. ClockFallback: 2 s / 16-sample 2nd-minimum outlier rejection + 3-packet >1.5 s step-reset.
    {
        s2n_cli::ClockFallback cf;
        (void)cf.push_and_age(1.0, 10.0);
        (void)cf.push_and_age(1.1, 10.02);
        // Single negative outlier (premature/corrupt timestamp) must NOT drag 2nd-min base down.
        double aOut = cf.push_and_age(1.2, 8.0);
        double aNorm = cf.push_and_age(1.3, 10.04);
        CHECK(std::fabs(cf.base_now() - 10.0) < 1e-6 && aNorm < 0.15 && aOut <= 0.05,
              "natclock: 2nd-min rejects single negative outlier (base=%.3f age=%.3f)", cf.base_now(), aNorm);

        // 1-2 spikes > 1.5 s do NOT step-reset; 3 consecutive step packets DO reset immediately.
        double s1 = cf.push_and_age(1.4, 14.0);
        double s2 = cf.push_and_age(1.5, 14.02);
        CHECK(s1 >= 2.9 && s2 >= 2.9 && cf.stepStreak == 2,
              "natclock: 1-2 delayed packets wait for 3-packet confirmation");
        double s3 = cf.push_and_age(1.6, 14.04);
        CHECK(s3 < 0.15 && std::fabs(cf.base_now() - 14.02) < 0.05 && cf.stepStreak == 0,
              "natclock: 3rd >1.5 s packet triggers immediate step-reset (age=%.3f base=%.3f)", s3, cf.base_now());
    }

    // 3. syn_uid_from_name: negative range [-2147483647, -1], non-zero, 10-digit actor name no overflow.
    {
        int32_t s1 = s2n_cli::syn_uid_from_name("2147384852");
        int32_t s2 = s2n_cli::syn_uid_from_name("2147384240");
        int32_t s3 = s2n_cli::syn_uid_from_name("9999999999");
        int32_t s0 = s2n_cli::syn_uid_from_name("0");
        CHECK(s1 < 0 && s1 > INT32_MIN && s2 < 0 && s2 > INT32_MIN && s3 < 0 && s3 > INT32_MIN && s0 < 0 &&
                  s0 > INT32_MIN && s1 != s2 && s1 != s3,
              "uid_split: 64->31-bit FNV1a syn UIDs strictly negative, distinct, never 0 or INT32_MIN");

        // unique_host_rows must deduplicate negative syn UIDs too (reserving only 0 as no-identity).
        std::vector<s2nmc::HostRowKey> rows = {
            {s1, false, 50.0},
            {s1, false, 10.0},
            {0, false, 5.0},
            {0, true, 1.0},
        };
        auto kept = s2nmc::unique_host_rows(rows);
        CHECK(kept.size() == 3 && kept[0] == 1 && kept[1] == 2 && kept[2] == 3,
              "uid_split: unique_host_rows deduplicates negative syn UIDs and preserves uid==0 rows (n=%zu)",
              kept.size());

        // local_pick CandOk fallthrough: when byUid actor fails class/species check, must fall through to byQg.
        std::unordered_map<int32_t, uintptr_t> byUid = {{777, 0xA001}};
        std::unordered_map<std::string, uintptr_t> byQg = {{"00112233445566778899AABBCCDDEEFF", 0xB002}};
        bool viaQg = false;
        uintptr_t picked = s2nmc::local_pick(
            777, "00112233445566778899AABBCCDDEEFF", true, byUid, byQg, [](uintptr_t) { return int32_t{0}; },
            [](int32_t) { return false; }, viaQg, [](uintptr_t cand) { return cand != 0xA001; });
        CHECK(picked == 0xB002 && viaQg,
              "natclsbind: byUid class mismatch falls through to byQg instead of returning null");
    }

    // 4. CoverNearGate: 60 cm enter / 150 cm exit Schmitt hysteresis, |dz| <= 120 cm, 0.25 s cooldown.
    {
        s2n_cli::CoverNearGate cg;
        CHECK(!cg.step(true, 65.0, 0.0, 1.0, 60.0), "natcovr: does not enter at 65 cm > 60 cm");
        CHECK(cg.step(true, 55.0, 10.0, 1.0, 60.0), "natcovr: enters at 55 cm <= 60 cm");
        CHECK(cg.step(true, 140.0, 10.0, 1.5, 60.0), "natcovr: Schmitt hysteresis holds cover at 140 cm <= 150 cm");
        // Cooldown blocks immediate exit before 0.25 s
        cg.switchAt = 2.0;
        CHECK(cg.step(true, 160.0, 10.0, 2.1, 60.0), "natcovr: 0.25 s cooldown holds mode before 0.25 s");
        CHECK(!cg.step(true, 160.0, 10.0, 2.3, 60.0), "natcovr: exits at 160 cm > 150 cm once cooldown elapsed");
        // Re-entry blocked during cooldown
        CHECK(!cg.step(true, 30.0, 0.0, 2.4, 60.0), "natcovr: 0.25 s cooldown delays re-entry");
        CHECK(cg.step(true, 30.0, 0.0, 2.6, 60.0), "natcovr: re-enters after cooldown");
        // Vertical |dz| > 120 cm immediately exits cover
        CHECK(!cg.step(true, 20.0, 125.0, 2.7, 60.0), "natcovr: |dz| > 120 cm exits cover immediately");
    }
}

static void t_vendor_authority()
{
    // 1. VendHandState: immediate follow->talk, 0.5 s debounce on release, immediate drop on death/>600 cm, 60 s trade
    // hold cap.
    {
        s2n_cli::VendHandState vh;
        CHECK(!vh.step(false, true, true, 120.0, 1.0), "vend_hand: starts in follow mode");
        CHECK(!vh.step(true, true, true, 650.0, 1.1), "vend_hand: ignores talk beyond 600 cm");
        CHECK(!vh.step(true, true, false, 100.0, 1.2), "vend_hand: ignores talk when local player is dead");
        CHECK(vh.step(true, true, true, 150.0, 2.0), "vend_hand: enters talk mode immediately within 600 cm");
        CHECK(vh.step(false, true, true, 150.0, 2.2), "vend_hand: 0.5 s debounce holds talk at +0.2 s");
        CHECK(vh.step(false, true, true, 150.0, 2.65), "vend_hand: still held before 0.5 s elapses from first untalk");
        CHECK(!vh.step(false, true, true, 150.0, 2.75), "vend_hand: exits talk mode after >= 0.5 s untalk");

        // Re-enter talk, verify death or walking > 600 cm drops talk immediately (no sticky latch)
        CHECK(vh.step(true, true, true, 100.0, 5.0), "vend_hand: re-enters talk");
        CHECK(!vh.step(true, true, false, 100.0, 5.05), "vend_hand: player death immediately drops talk");
        CHECK(vh.step(true, true, true, 100.0, 6.0), "vend_hand: re-enters talk for distance check");
        CHECK(!vh.step(true, true, true, 601.0, 6.05), "vend_hand: distance > 600 cm immediately drops talk");

        // Trade soft-hold on cli_lost: holds up to 60 s, then releases cleanly
        CHECK(vh.step(true, true, true, 100.0, 10.0), "vend_hand: active talk before cli_lost");
        CHECK(vh.should_hold_lost(true, true, true, true, 100.0, 10.0), "vend_hand: soft-hold active at t=0 s");
        CHECK(vh.should_hold_lost(true, true, true, true, 100.0, 69.5), "vend_hand: soft-hold active at t=59.5 s");
        CHECK(!vh.should_hold_lost(true, true, true, true, 100.0, 70.5),
              "vend_hand: soft-hold expires past 60 s safety cap");
        vh.reset();
        CHECK(!vh.talking && vh.holdSince < 0.0, "vend_hand: reset clears talk and soft-hold timers");
    }

    // 2. Reflected FBoolProperty bit-masked RMW preserves neighboring bits in the same byte.
    {
        const uint8_t orig = 0xA5u; // bits 7,5,2,0 set
        const uint8_t setBit3 = s2n_cli::seat_rmw_byte(orig, 0x08u, 0x08u, true);
        CHECK(setBit3 == 0xADu, "seat_rmw: setting bit 3 preserves all neighboring bits (got 0x%02x)", setBit3);
        const uint8_t clrBit3 = s2n_cli::seat_rmw_byte(setBit3, 0x08u, 0x08u, false);
        CHECK(clrBit3 == 0xA5u, "seat_rmw: clearing bit 3 restores exact neighbor bits (got 0x%02x)", clrBit3);
    }

    // 3. Immortal vendor HP acceptance in pend_tick when K.pend.isVendNpc is true.
    {
        CHECK(!s2n_cli::vend_hp_accept(5000.f, 4000.f, false), "vend_hp: non-vendor rejects hp >= cls_cut");
        CHECK(s2n_cli::vend_hp_accept(5000.f, 4000.f, true), "vend_hp: immortal vendor accepted when isVendNpc=true");
        CHECK(!s2n_cli::vend_hp_accept(0.f, 4000.f, true), "vend_hp: zero/invalid HP still rejected");
    }

    // 4. Vendor/fixed spawn policy: natfixcreate/natfixwait + sidHere 30 s grace + vendTries<=2 fallback bypassing
    // badSid.
    {
        using A = s2n_cli::VendSpawnAction;
        CHECK(s2n_cli::vend_spawn_policy(true, false, true, true, 40.0, 10.0, false, true, 0, false, true) == A::kWait,
              "vend_spawn: natfixcreate=0 waits");
        CHECK(s2n_cli::vend_spawn_policy(true, true, true, true, 20.0, 10.0, true, true, 0, false, true) == A::kWait,
              "vend_spawn: sidHere enforces 30 s grace even when natfixwait=10 s");
        CHECK(s2n_cli::vend_spawn_policy(true, true, true, true, 31.0, 10.0, true, true, 0, false, true) ==
                  A::kSpawnProto,
              "vend_spawn: proceeds to proto spawn after grace");
        CHECK(s2n_cli::vend_spawn_policy(true, true, true, true, 31.0, 10.0, false, true, 2, false, true) ==
                  A::kSpawnFallbackCopy,
              "vend_spawn: after 2 proto tries falls back to Nola_NpcCopy");
        CHECK(s2n_cli::vend_spawn_policy(true, true, true, true, 31.0, 10.0, false, true, 0, true, true) ==
                  A::kSpawnFallbackCopy,
              "vend_spawn: bad proto SID falls back to Nola_NpcCopy instead of stalling");
        CHECK(s2n_cli::vend_spawn_policy(true, true, true, true, 31.0, 10.0, false, true, 2, true, false) == A::kGiveUp,
              "vend_spawn: gives up cleanly when fallback copy unavailable");
    }
}

static void t_visual_polish_and_gates()
{
    // 1. 4 Hz reflected props_frame: jnt_item socket match, refresh cadence, zero-work skip, dead-slot compaction.
    {
        CHECK(s2n_vis::is_item_socket("jnt_item") && s2n_vis::is_item_socket("JNT_ITEM"),
              "props: jnt_item socket match is case-insensitive");
        CHECK(!s2n_vis::is_item_socket("jnt_head") && !s2n_vis::is_item_socket("jnt_item_2") &&
                  !s2n_vis::is_item_socket(""),
              "props: non-jnt_item sockets rejected");
        CHECK(!s2n_vis::props_refresh_due(10.10, 10.0) && !s2n_vis::props_refresh_due(10.24, 10.0),
              "props: 4 Hz refresh throttled under 0.25 s");
        CHECK(s2n_vis::props_refresh_due(10.25, 10.0) && s2n_vis::props_refresh_due(1.0, 10.0),
              "props: 4 Hz refresh fires at 0.25 s and on clock rewind");
        CHECK(!s2n_vis::props_frame_should_run(true, 0u) && !s2n_vis::props_frame_should_run(false, 2u),
              "props: per-frame snap skips empty heldProps and natprops=0");
        CHECK(s2n_vis::props_frame_should_run(true, 1u), "props: per-frame snap runs when natprops=1 and heldPropN>0");

        struct FakeSlot
        {
            int id = 0;
            bool alive = false;
        };
        FakeSlot slots[s2n_vis::kMaxHeldProps] = {{1, false}, {2, true}, {3, false}, {4, true}};
        const uint8_t kept = s2n_vis::compact_held_props(slots, 4u, [](const FakeSlot &s) { return s.alive; });
        CHECK(kept == 2u && slots[0].id == 2 && slots[1].id == 4 && slots[2].id == 0 && slots[3].id == 0,
              "props: dead WRef slots compacted in-place with trailing slots cleared");
    }

    // 2. Throttled natmshort=1: host 20 Hz wrap -> <=4 Hz seq bump + loopHold; all 3 client play paths choose SetPos.
    {
        double lastEmit = 10.0;
        bool hold = false;
        int bumps = 0;
        // Simulate 20 Hz wraps (50 ms apart) over 1.0 s on a 0.15 s short montage.
        for (int i = 1; i <= 20; ++i)
        {
            const double t = 10.0 + i * 0.05;
            const auto st = s2n_vis::host_mont_step(true, true, 0.14f, 0.01f, false, 0.15f, hold, t, lastEmit);
            hold = st.loopHold;
            if (st.bumpSeq)
            {
                ++bumps;
                lastEmit = t;
            }
        }
        CHECK(bumps == 4 && hold, "natmshort: 20 Hz short-montage wrap throttled to 4 Hz with loopHold=true (bumps=%d)",
              bumps);

        // Long montage (>= 0.25 s) or natmshort=0 still bumps immediately on wrap.
        const auto longWrap = s2n_vis::host_mont_step(true, true, 0.30f, 0.01f, false, 0.35f, false, 10.05, 10.0);
        CHECK(longWrap.bumpSeq && !longWrap.loopHold, "natmshort: normal montage >=0.25 s wraps immediately");
        const auto offWrap = s2n_vis::host_mont_step(false, true, 0.14f, 0.01f, false, 0.15f, false, 10.05, 10.0);
        CHECK(offWrap.bumpSeq && !offWrap.loopHold, "natmshort: natmshort=0 preserves immediate wrap");
        const auto sw = s2n_vis::host_mont_step(true, false, 0.14f, 0.01f, false, 0.15f, true, 10.05, 10.0);
        CHECK(sw.bumpSeq && !sw.loopHold, "natmshort: montage switch clears loopHold and emits immediately");

        // All 3 client play paths (overlay, main, mutant): SetPos when natmshort && isPlaying, Play when !isPlaying.
        using Op = s2n_vis::ClientMontOp;
        const auto dOverlay = s2n_vis::client_mont_action(true, true, true, false, true, 0.12);
        CHECK(dOverlay.op == Op::kSetPos && dOverlay.pos == 0.0f,
              "natmshort: overlay path uses SetPos(0) on loopHold when already playing");
        const auto dMain = s2n_vis::client_mont_action(true, false, true, false, false, 0.12);
        CHECK(dMain.op == Op::kSetPos && dMain.pos > 0.11f && dMain.pos < 0.13f,
              "natmshort: main path uses SetPos(at) when already playing even if not cur");
        const auto dMut = s2n_vis::client_mont_action(true, true, false, false, false, 0.12);
        CHECK(dMut.op == Op::kPlay, "natmshort: mutant/main/overlay path calls Play when not yet playing");
        const auto dOff = s2n_vis::client_mont_action(false, true, true, false, false, 0.12);
        CHECK(dOff.op == Op::kPlay, "natmshort: natmshort=0 restores legacy Play when not cur");
    }

    // 3. Zero-Realloc nathit ring write: append up to max, evict slot 0 when full, fail-soft on max==0/bad args.
    {
        constexpr size_t kStride = 16;
        uint8_t buf[3 * kStride]{};
        int32_t num = 0;
        uint8_t elem[kStride]{};
        for (uint8_t v = 1; v <= 3; ++v)
        {
            std::memset(elem, v, kStride);
            const auto r = s2n_vis::hit_ring_write(buf, num, 3, kStride, elem);
            CHECK(r.ok && !r.evicted && r.slot == static_cast<int32_t>(v - 1) && num == static_cast<int32_t>(v),
                  "nathit: appends into free slot %u without eviction", (unsigned)(v - 1));
        }
        // Array full (num==3, max==3): 4th write must evict slot 0 (1), shifting [2,3] -> [2,3,4] with zero realloc!
        std::memset(elem, 4, kStride);
        const auto r4 = s2n_vis::hit_ring_write(buf, num, 3, kStride, elem);
        CHECK(r4.ok && r4.evicted && r4.slot == 2 && num == 3 && buf[0] == 2 && buf[kStride] == 3 &&
                  buf[2 * kStride] == 4,
              "nathit: full Hits array evicts slot 0 in-place with zero realloc");

        // max==1 overwrites slot 0 cleanly.
        uint8_t b1[kStride]{};
        int32_t n1 = 1;
        b1[0] = 7;
        std::memset(elem, 9, kStride);
        const auto r1 = s2n_vis::hit_ring_write(b1, n1, 1, kStride, elem);
        CHECK(r1.ok && r1.evicted && r1.slot == 0 && n1 == 1 && b1[0] == 9, "nathit: max==1 overwrites slot 0 cleanly");

        // Fail-soft on zero capacity, null data, or out-of-range num/max.
        int32_t n0 = 0;
        CHECK(!s2n_vis::hit_ring_write(buf, n0, 0, kStride, elem).ok &&
                  !s2n_vis::hit_ring_write(nullptr, n0, 3, kStride, elem).ok &&
                  !s2n_vis::hit_ring_write(buf, n0, 65, kStride, elem).ok,
              "nathit: rejects max==0, null buffer, and max>64 without allocation");

        // Hit seq dedupe.
        bool hasDone = false;
        uint16_t doneSeq = 0;
        CHECK(!s2n_vis::hit_seq_accept(0u, hasDone, doneSeq), "nathit: seq 0 ignored");
        CHECK(s2n_vis::hit_seq_accept(1u, hasDone, doneSeq) && !s2n_vis::hit_seq_accept(1u, hasDone, doneSeq) &&
                  s2n_vis::hit_seq_accept(2u, hasDone, doneSeq),
              "nathit: applies each distinct non-zero hit seq once");
    }

    // 4. Damage hook gate ordering (dd_detour + dd_apply_seh): killBypass > hitshield > local-only stimm.
    {
        using A = s2n_vis::DdGateAction;
        CHECK(s2n_vis::dd_detour_gate(true, true, true, true) == A::kKillBypass,
              "dd_gate: killBypass takes priority over hitshield and stimm");
        CHECK(s2n_vis::dd_detour_gate(false, true, true, true) == A::kBlockShield,
              "dd_gate: hitshield blocks before stimm");
        CHECK(s2n_vis::dd_detour_gate(false, false, true, true) == A::kBlockStimm,
              "dd_gate: stimm blocks local player damage");
        CHECK(s2n_vis::dd_detour_gate(false, false, false, true) == A::kAllow,
              "dd_gate: stimm never blocks non-local entity damage");
        CHECK(s2n_vis::dd_apply_should_block(true) && !s2n_vis::dd_apply_should_block(false),
              "dd_gate: dd_apply_seh blocks when hitshield matches entity uid");
    }
}

static void t_vend_latch()
{
    using namespace s2n_cli;
    constexpr uint32_t kAlive = 1;
    // A stationary vendor whose host flag drops for a moment stays a vendor.
    {
        VendLatch l;
        l.anchor(1000, 2000);
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        for (int i = 0; i < 50; ++i)
        {
            const uint32_t fl = (i % 2) ? (kAlive | kHostFlVendor) : kAlive;
            CHECK(!l.step(vend, how, fl, 1000.0 + (i % 5), 2000.0, false, i * 0.1),
                  "vend latch: transient flag drop %d", i);
        }
        CHECK(vend && how == CopyHow::kAdoptSoft && !l.released, "vend latch: stationary vendor stays soft");
        CHECK(!l.step(vend, how, kAlive, 1000.0 + kVendPromoteDispCm, 2000.0, false, 9.0),
              "vend latch: at the limit stays");
    }
    // A threat that persists promotes: vendor cleared, soft -> full, no proximity re-latch.
    {
        VendLatch l;
        l.anchor(0, 0);
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 10.0),
              "vend latch: the first threat sample waits");
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 10.0 + kVendPromoteHoldS - 0.05),
              "vend latch: a threat shorter than the hold waits");
        CHECK(l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 10.0 + kVendPromoteHoldS),
              "vend latch: a persistent threat promotes");
        CHECK(!vend && l.released && how == CopyHow::kAdoptFull, "vend latch: promoted to a driven full adoption");
        CHECK(npc_driven(how, vend) && !npc_driven(CopyHow::kAdoptSoft, true) &&
                  !npc_driven(CopyHow::kAdoptSoft, false),
              "vend latch: driven only after promotion");
        CHECK(!l.relatch_ok() && !l.latch(kAlive, true), "vend latch: no proximity re-latch for this life");
        CHECK(l.latch(kAlive | kHostFlVendor, false), "vend latch: the host flag still latches");
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 20.0), "vend latch: promotion happens once");
    }
    // Walking away from the post promotes without a threat, once the walk has lasted the hold.
    {
        VendLatch l;
        l.anchor(500, 500);
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        CHECK(!l.step(vend, how, kAlive, 500 + 399, 500, false, 1.0), "vend latch: 399 cm is still the post");
        CHECK(!l.step(vend, how, kAlive, 500 + 401, 500, false, 2.0), "vend latch: > 400 cm starts the hold");
        CHECK(l.step(vend, how, kAlive, 500 + 401, 500, false, 2.0 + kVendPromoteHoldS) && !vend &&
                  how == CopyHow::kAdoptFull,
              "vend latch: > 400 cm for the hold promotes");
    }
    // A real vendor drawing a weapon in a hub while its host flag flaps stays a vendor.
    {
        VendLatch l;
        l.anchor(0, 0);
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        bool promoted = false;
        for (int i = 0; i < 60; ++i)
        {
            const double now = 100.0 + i * 0.4;
            // Flag present on every third sample: the threat never persists without it for the hold.
            const uint32_t fl = kAlive | kHostFlThreat | ((i % 3 == 0) ? kHostFlVendor : 0u);
            promoted |= l.step(vend, how, fl, 0, 0, false, now);
        }
        CHECK(!promoted && vend && how == CopyHow::kAdoptSoft && !l.released,
              "vend latch: a flapping host flag during a threat never promotes");
        // The same threat with the flag gone for good promotes after the hold.
        l.step(vend, how, kAlive | kHostFlThreat | kHostFlVendor, 0, 0, false, 199.0);
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 200.0), "vend latch: flag gone, hold starts");
        CHECK(l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 200.0 + kVendPromoteHoldS) && l.released,
              "vend latch: flag gone for the hold promotes");
    }
    // A threat that clears inside the hold restarts it.
    {
        VendLatch l;
        l.anchor(0, 0);
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 5.0), "vend latch: threat begins");
        CHECK(!l.step(vend, how, kAlive, 0, 0, false, 5.8), "vend latch: threat clears");
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 6.2),
              "vend latch: a new threat restarts the hold");
        CHECK(l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 6.2 + kVendPromoteHoldS),
              "vend latch: then promotes");
    }
    // The host flag, or an open trade, always wins.
    {
        VendLatch l;
        l.anchor(0, 0);
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        CHECK(!l.step(vend, how, kAlive | kHostFlVendor | kHostFlThreat, 9000, 0, false, 50.0),
              "vend latch: flag wins");
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 9000, 0, true, 60.0), "vend latch: trading wins");
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 9000, 0, true, 70.0), "vend latch: trading keeps winning");
        CHECK(vend && how == CopyHow::kAdoptSoft && !l.released, "vend latch: still a vendor");
    }
    // Entries that are not vendors, and spawned copies, are not touched / keep their mode.
    {
        VendLatch l;
        bool vend = false;
        int how = CopyHow::kAdoptSoft;
        CHECK(!l.step(vend, how, kAlive | kHostFlThreat, 0, 0, false, 1.0) && how == CopyHow::kAdoptSoft,
              "vend latch: a non-vendor is not promoted");
        VendLatch s;
        s.anchor(0, 0);
        bool sv = true;
        int sh = CopyHow::kSpawned;
        s.step(sv, sh, kAlive | kHostFlThreat, 0, 0, false, 1.0);
        CHECK(s.step(sv, sh, kAlive | kHostFlThreat, 0, 0, false, 1.0 + kVendPromoteHoldS) && !sv &&
                  sh == CopyHow::kSpawned,
              "vend latch: a spawned vendor copy keeps its mode");
    }
    // natkept=1 adopts soft, except for an NPC promoted out of vendor mode in this life.
    CHECK(kept_soft_adopt(1, false, true), "kept adopt: natkept=1 adopts an ordinary native soft");
    CHECK(!kept_soft_adopt(1, false, false), "kept adopt: natkept=1 does not re-adopt a promoted vendor soft");
    CHECK(!kept_soft_adopt(1, true, true), "kept adopt: a host-flagged vendor takes the vendor path");
    CHECK(!kept_soft_adopt(2, false, true) && !kept_soft_adopt(0, false, true), "kept adopt: other modes unchanged");
    // Without an anchor the first step only records one.
    {
        VendLatch l;
        bool vend = true;
        int how = CopyHow::kAdoptSoft;
        CHECK(!l.step(vend, how, kAlive, 7000, 7000, false, 1.0) && l.anchored && l.ax == 7000,
              "vend latch: lazy anchor");
        l.reset();
        CHECK(!l.released && !l.anchored, "vend latch: reset starts a new life");
    }
    // Vendor identity beats distance: a bartender standing 4 m from the table is a vendor by host flag or component.
    CHECK(vend_by_identity(false, false, true, false), "vend identity: host flag without table proximity");
    CHECK(vend_by_identity(false, false, false, true), "vend identity: trade component");
    CHECK(vend_by_identity(true, false, false, false) && vend_by_identity(false, true, false, false),
          "vend identity: taken vendor actor, table proximity");
    CHECK(!vend_by_identity(false, false, false, false), "vend identity: an ordinary NPC is not a vendor");
    // A native the population code hid is adopted soft when it is the host's vendor.
    CHECK(hidden_native_how(true, false) == CopyHow::kAdoptSoft, "hidden vendor native: adopt soft");
    CHECK(hidden_native_how(true, true) == CopyHow::kAdoptHidden, "hidden vendor native: host hidden stays hidden");
    CHECK(hidden_native_how(false, false) == CopyHow::kAdoptHidden, "hidden ordinary native: adopt hidden");
    // A vendor row the host drops for a moment is held, then released.
    CHECK(vend_lost_hold(true, true, 5.0, 4.0), "vend hold: an explicit drop is held shortly");
    CHECK(!vend_lost_hold(true, true, kVendLostGraceS + 1.0, 4.0), "vend hold: an explicit drop is not held for ever");
    CHECK(vend_lost_hold(true, false, 4.0 + kVendLostGraceS - 1.0, 4.0), "vend hold: a timeout gets the grace on top");
    CHECK(!vend_lost_hold(true, false, 4.0 + kVendLostGraceS + 1.0, 4.0), "vend hold: grace is bounded");
    CHECK(!vend_lost_hold(false, true, 1.0, 4.0), "vend hold: only vendors are held");
}

// A lunge: the host runs 20 m/s along x for one second, snapshots at 10 Hz with network delay and jitter.
static double kin_lunge_err(const s2n_cli::KinCfg &base, unsigned lostMask, int *snaps)
{
    constexpr double kV = 2000.0, kLunge0 = 0.5, kLunge1 = 1.5, kLatency = 0.06;
    auto hostX = [&](double t) { return kV * std::clamp(t - kLunge0, 0.0, kLunge1 - kLunge0); };
    auto hostVx = [&](double t) { return (t >= kLunge0 && t < kLunge1) ? kV : 0.0; };
    struct Arr
    {
        double recv, host;
    };
    std::vector<Arr> arr;
    for (int i = 0; i <= 30; ++i)
    {
        if (i >= 8 && i <= 11 && (lostMask & (1u << (i - 8))))
            continue;
        const double jit = ((i * 7) % 5 - 2) * 0.01;
        arr.push_back({i * 0.1 + kLatency + jit, i * 0.1});
    }
    std::sort(arr.begin(), arr.end(), [](const Arr &a, const Arr &b) { return a.recv < b.recv; });
    std::vector<s2n_cli::KinSmp> ks;
    double kx = 0, ky = 0, worst = 0;
    size_t next = 0;
    constexpr double dt = 1.0 / 60.0;
    for (double t = 0.0; t < 2.6; t += dt)
    {
        while (next < arr.size() && arr[next].recv <= t)
        {
            ks.push_back({arr[next].recv, hostX(arr[next].host), 0, 0, 0, hostVx(arr[next].host), 0});
            if (ks.size() > 16)
                ks.erase(ks.begin());
            ++next;
        }
        if (ks.empty())
            continue;
        s2n_cli::KinCfg c = base;
        c.hostSp = std::hypot(ks.back().vx, ks.back().vy);
        const s2n_cli::KinLimits l0 = s2n_cli::kin_limits(c, 0.0);
        s2n_cli::KinTarget kt;
        if (!s2n_cli::kin_target(ks.data(), (int)ks.size(), t - l0.delayMs / 1000.0, c.mut, l0.extMs, kt))
            continue;
        const s2n_cli::KinXY st = s2n_cli::kin_step_xy(kx, ky, kt, dt, c);
        kx = st.x;
        ky = st.y;
        if (st.snapped && snaps)
            ++*snaps;
        if (t >= 0.8)
            worst = std::max(worst, std::fabs(hostX(t) - kx));
    }
    return worst;
}

static void t_dead_audio()
{
    using s2nmc::DeadMutantAudio;
    DeadMutantAudio a;
    CHECK(!a.due(10.0, true, false, false) && a.deadSince < 0, "dead audio: an alive mutant never stops");
    CHECK(!a.due(11.0, false, true, true), "dead audio: only mutants");
    CHECK(!a.due(12.0, true, true, true), "dead audio: the wait starts at the first dead sample");
    CHECK(!a.due(12.0 + DeadMutantAudio::kDelayS - 0.01, true, true, true), "dead audio: not before 3 s");
    CHECK(a.due(12.0 + DeadMutantAudio::kDelayS, true, true, true), "dead audio: stops at 3 s");
    CHECK(!a.due(20.0, true, true, true) && !a.due(30.0, true, true, true), "dead audio: stops once");
    // A local-dead flap restarts the wait.
    DeadMutantAudio b;
    CHECK(!b.due(1.0, true, true, true), "dead audio: flap, dead");
    CHECK(!b.due(3.5, true, true, false) && b.deadSince < 0, "dead audio: flap, the actor reports alive again");
    CHECK(!b.due(4.0, true, true, true), "dead audio: flap, dead again restarts the wait");
    CHECK(!b.due(6.9, true, true, true) && b.due(7.0, true, true, true), "dead audio: flap, 3 s after the restart");
    // A revive/take/hot_adopt/release re-arms it.
    b.reset();
    CHECK(!b.stopped && b.deadSince < 0, "dead audio: reset re-arms");
    CHECK(!b.due(100.0, true, true, true) && b.due(103.0, true, true, true), "dead audio: stops again after a reset");
}

static void t_recovery()
{
    // Snap teleport back-off: the first retry is immediate, then it doubles up to a minute.
    const double want[13] = {0, 0, 2, 4, 8, 16, 32, 60, 60, 60, 60, 60, 60};
    for (int f = 0; f <= 12; ++f)
        CHECK(s2nmc::tele_wait(f) == want[f], "tele_wait(%d) = %.0f, want %.0f", f, s2nmc::tele_wait(f), want[f]);
    CHECK(s2nmc::tele_wait(-3) == 0.0 && s2nmc::tele_wait(1000) == 60.0, "tele_wait: out-of-range fail counts clamp");
    bool jitterOk = true;
    for (int uid = -50; uid < 200; ++uid)
        jitterOk = jitterOk && s2nmc::tele_jitter(uid) >= 0.0 && s2nmc::tele_jitter(uid) < 1.0;
    CHECK(jitterOk, "tele_jitter stays under a second");
    CHECK(s2nmc::tele_jitter(8) == s2nmc::tele_jitter(0) && s2nmc::tele_jitter(1) != s2nmc::tele_jitter(2),
          "tele_jitter spreads uids");

    // A given-up copy is retried after natgiveup seconds, never when it is 0.
    CHECK(!s2n_cli::giveup_expired(30.0, 100.0, 129.9), "giveup: still given up before the wait");
    CHECK(s2n_cli::giveup_expired(30.0, 100.0, 130.0), "giveup: retried after the wait");
    CHECK(!s2n_cli::giveup_expired(0.0, 100.0, 1e9), "giveup: natgiveup=0 keeps it given up");

    // Fixed rows keep their native look; a spawned fallback copy that was sent a look wears it.
    using namespace s2n_cli;
    CHECK(fixed_row_keeps_look(true, 256u | 1u, CopyHow::kAdoptSoft, true), "fixed row: adopted native keeps its look");
    CHECK(fixed_row_keeps_look(true, 256u, CopyHow::kAdoptHidden, false), "fixed row: adopted hidden keeps its look");
    CHECK(!fixed_row_keeps_look(true, 256u | 1u, CopyHow::kSpawned, true),
          "fixed row: a spawned copy applies the look");
    CHECK(fixed_row_keeps_look(true, 256u | 1u, CopyHow::kSpawned, false),
          "fixed row: a spawned copy with no look takes the fixed path");
    CHECK(!fixed_row_keeps_look(true, 1u, CopyHow::kAdoptSoft, true), "fixed row: a non-fixed row is not fixed");
    CHECK(!fixed_row_keeps_look(false, 256u, CopyHow::kAdoptSoft, true), "fixed row: natfixed off disables it");

    // Dead quest NPCs are listed only with the quest option, and the option does not widen anything else.
    s2nmc::FreshDead off, on;
    on.questOk = true;
    for (s2nmc::FreshDead *f : {&off, &on})
    {
        f->all = true;
        f->begin(1.0, 0);
    }
    CHECK(!off.dead_ok(7, 2.0, true), "quest dead: not listed by default");
    CHECK(on.dead_ok(7, 2.0, true), "quest dead: listed with the option");
    CHECK(!on.dead_ok(7, 2.0, true), "quest dead: listed once");
    CHECK(off.dead_ok(8, 2.0, false), "quest dead: a plain dead NPC is unaffected");
}

static void t_probe_cache()
{
    // A per-actor answer is probed once per actor object; a recycled slot at the same address is probed again.
    s2n_cli::ProbeCache<int> c;
    int gen = 1; // generation of the object currently at address 0x10
    int probes = 0;
    bool answer = true;
    auto ask = [&](uintptr_t key) {
        return c.get(
            key, [&](int stamp) { return stamp == gen; }, [&] { return gen; },
            [&] {
                ++probes;
                return answer;
            });
    };
    CHECK(ask(0x10) && probes == 1, "probe cache: the first ask probes");
    answer = false;
    CHECK(ask(0x10) && probes == 1, "probe cache: the second ask is answered from the cache");
    CHECK(!ask(0x20) && probes == 2, "probe cache: another actor is probed on its own");
    ++gen; // the slot at 0x10 is recycled for another actor
    CHECK(!ask(0x10) && probes == 3, "probe cache: a recycled slot is probed again, not answered from the old actor");
    CHECK(!ask(0x10) && probes == 3, "probe cache: and then cached again");
    // At the cap the table starts over: older answers are probed again, the table never grows past it.
    s2n_cli::ProbeCache<int> big;
    int n = 0;
    for (uintptr_t k = 1; k <= s2n_cli::ProbeCache<int>::kCap + 5; ++k)
        big.get(
            k, [](int) { return true; }, [] { return 0; },
            [&] {
                ++n;
                return false;
            });
    CHECK(big.m.size() <= s2n_cli::ProbeCache<int>::kCap, "probe cache: bounded (%zu)", big.m.size());
    const int before = n;
    big.get(
        1, [](int) { return true; }, [] { return 0; },
        [&] {
            ++n;
            return false;
        });
    CHECK(n == before + 1, "probe cache: an actor from before the reset is probed again");
}

static void t_kin_lunge()
{
    using namespace s2n_cli;
    KinCfg m;
    m.mut = true;
    m.sprint = 700.0;
    m.natkind = 60.0;
    m.natkinext = 250.0;
    m.natkinsnap = 300.0;
    m.natking = 10.0;
    KinCfg lunging = m;
    lunging.hostSp = 2000.0;
    CHECK(kin_fast(lunging) && kin_limits(lunging, 0.0).lifted, "kin lunge: a 20 m/s lunge lifts the speed cap");
    int snaps = 0;
    const double clean = kin_lunge_err(m, 0u, &snaps);
    CHECK(clean < 250.0, "kin lunge: 20 m/s lunge stays within 250 cm (%.0f)", clean);
    CHECK(snaps == 0, "kin lunge: no snap during the lunge (%d)", snaps);
    const double oneLost = kin_lunge_err(m, 1u << 1, &snaps);
    CHECK(oneLost < 250.0 && snaps == 0, "kin lunge: one lost snapshot stays within 250 cm (%.0f, snaps=%d)", oneLost,
          snaps);
    // Two lost snapshots in a row (a 300 ms hole): the lifted extrapolation carries further than the standing one.
    KinCfg standing = m;
    standing.sprint = 1e9;
    const double holeFast = kin_lunge_err(m, 6u, &snaps);
    const double holeStanding = kin_lunge_err(standing, 6u, &snaps);
    // The plain lunge is bound by the network delay alone (a standing mutant lags the same), so only the hole
    // separates the lifted extrapolation from the standing one; the margin is what a 150 ms extension buys.
    CHECK(holeFast < 380.0 && holeStanding > 400.0 && holeFast < 0.9 * holeStanding,
          "kin lunge: a snapshot hole is bridged further (%.0f vs %.0f)", holeFast, holeStanding);

    // Limits: walking mutants keep the standing limits, humans are untouched.
    KinCfg w = m;
    w.hostSp = 300.0;
    const KinLimits sl = kin_limits(w, 20.0);
    CHECK(!sl.lifted && sl.delayMs == 30.0 && sl.extMs == 100.0 && sl.snapXY == 200.0 && sl.gainXY == 20.0 &&
              sl.maxCatchCmS == 0.0,
          "kin limits: standing mutant limits unchanged");
    KinCfg f = m;
    f.hostSp = 700.0 * kKinFastRatio + 1.0;
    const KinLimits fl = kin_limits(f, 20.0);
    CHECK(fl.lifted && fl.extMs == kKinMutExtFastMs && fl.snapXY >= kKinLiftSnapCm && fl.maxCatchCmS >= kKinCatchMinCmS,
          "kin limits: faster than 1.2x sprint lifts the cap");
    const KinLimits el = kin_limits(w, kKinLiftErrCm + 1.0);
    CHECK(el.lifted && el.extMs == 100.0, "kin limits: a large error lifts the snap but not the extrapolation");
    KinCfg h = m;
    h.mut = false;
    h.hostSp = 5000.0;
    const KinLimits hl = kin_limits(h, 500.0);
    CHECK(!hl.lifted && hl.delayMs == 60.0 && hl.extMs == 250.0 && hl.snapXY == 300.0 && hl.gainXY == 10.0,
          "kin limits: humans keep the configured limits");

    // Catch-up is smooth below the discontinuity threshold and snaps above it.
    KinTarget t;
    t.x = 800.0;
    const KinXY s1 = kin_step_xy(0, 0, t, 1.0 / 60.0, w);
    CHECK(!s1.snapped && s1.x > 0 && s1.x <= kKinCatchMinCmS / 60.0 + 1e-9,
          "kin step: 800 cm error is closed gradually");
    t.x = kKinLiftSnapCm + 100.0;
    CHECK(kin_step_xy(0, 0, t, 1.0 / 60.0, w).snapped, "kin step: a real discontinuity still snaps");
}

static void t_drift_top()
{
    s2n_cli::DriftTop d;
    CHECK(d.fmt() == "-", "drift top: empty");
    d.note(10, 100);
    d.note(11, 900);
    d.note(12, 300);
    d.note(13, 50);
    d.note(10, 700);
    d.note(14, 400);
    CHECK(d.fmt() == "11:900,10:700,14:400", "drift top: worst three by uid (%s)", d.fmt().c_str());
    d.reset();
    CHECK(d.fmt() == "-", "drift top: reset");
}

static void t_corpse_remake_gates()
{
    using namespace s2nmc;
    CHECK(dead_corpse_far(true, 400.f, 88.f, false, 10.f), "corpse far: beyond tolerance");
    CHECK(!dead_corpse_far(true, 100.f, 88.f, false, 40.f), "corpse far: inside tolerance");
    CHECK(dead_corpse_far(true, 100.f, 88.f, false, kDeadFloorDzCm + 1.f), "corpse far: another floor");
    CHECK(!dead_corpse_far(true, 100.f, 88.f, true, 400.f),
          "corpse far: hovering mutants are exempt from the floor rule");
    // Loot ownership alone does not block a remake; an open panel or takes in flight do.
    CHECK(dead_remake_due(true, true, 0, false, true, false, false), "remake: misplaced corpse, loot idle");
    CHECK(!dead_remake_due(true, true, 0, true, true, false, false), "remake: blocked while the loot UI is busy");
    CHECK(!dead_remake_due(true, true, 1, false, true, false, false), "remake: only once");
    CHECK(!dead_remake_due(true, true, 0, false, true, true, false),
          "remake: vertical-only offset is not misplacement");
    CHECK(dead_remake_due(true, true, 0, false, false, false, true), "remake: upright and still");
    CHECK(!dead_remake_due(true, false, 0, false, true, false, false), "remake: only a truly dead actor");
    CHECK(!dead_remake_due(false, true, 0, false, true, false, false), "remake: switch off");
    // Refused swap: the native corpse is hidden only when it is really away and nothing needs it.
    CHECK(refused_native_hide(true, false, false, false, 0, false), "refused native: far corpse is hidden");
    CHECK(!refused_native_hide(false, false, false, false, 0, false), "refused native: unknown position stays");
    CHECK(!refused_native_hide(true, true, false, false, 0, false), "refused native: corpse in place stays");
    CHECK(!refused_native_hide(true, false, true, false, 0, false), "refused native: already hidden by us");
    CHECK(!refused_native_hide(true, false, false, true, 0, false), "refused native: hidden by the game");
    CHECK(!refused_native_hide(true, false, false, false, 1, false), "refused native: after a remake");
    // Busy covers the open loot UI and takes in flight; a binding the loot system merely holds does not block the
    // hide (the binding is handed to the replacement), or the world keeps two corpses.
    CHECK(!refused_native_hide(true, false, false, false, 0, true), "refused native: open or takes in flight");
    // A remade corpse is reported as restoring until its replacement shows.
    CHECK(s2nat::corpse_restoring(false, 1, false), "restoring: remade, replacement not shown");
    CHECK(!s2nat::corpse_restoring(true, 1, false), "restoring: replacement shown");
    CHECK(!s2nat::corpse_restoring(false, 0, false), "restoring: never remade");
    CHECK(!s2nat::corpse_restoring(false, 1, true), "restoring: host alive again");
    CHECK(s2nat::kBodyRestoring < 0, "restoring: distinct from every entry state (0..5)");
}

static void t_ent_gate()
{
    using namespace s2n_nd;
    constexpr size_t span = s2n::off::kObjEntId + sizeof(uint32_t);
    CHECK(ent_gate(true, 0x00000250'12345670ull, span) == EntSkip::ok, "ent gate: well-formed heap pointer passes");
    CHECK(ent_gate(true, kUserPtrMax - 0x17, span) == EntSkip::ok, "ent gate: last aligned pointer whose span fits");
    CHECK(ent_gate(true, kUserPtrMax - 0xF, span) == EntSkip::noncanonical, "ent gate: span one slot past the top");
    // The observed fault: a live actor whose object-data slot holds a value outside the user address space.
    CHECK(ent_gate(true, 0xFFFFFFFFFFFFFFF8ull, span) == EntSkip::noncanonical, "ent gate: kernel-range junk");
    CHECK(ent_gate(true, 0x0000800000000000ull, span) == EntSkip::noncanonical, "ent gate: first non-canonical");
    CHECK(ent_gate(true, 0xDDDDDDDDDDDDDDD8ull, span) == EntSkip::noncanonical, "ent gate: freed-heap fill");
    CHECK(ent_gate(true, kUserPtrMax - 7, span) == EntSkip::noncanonical, "ent gate: span runs past the top");
    CHECK(ent_gate(true, 0, span) == EntSkip::low, "ent gate: null slot");
    CHECK(ent_gate(true, 0x8000, span) == EntSkip::low, "ent gate: low page");
    CHECK(ent_gate(true, 0x00000250'12345674ull, span) == EntSkip::unaligned, "ent gate: unaligned");
    // A stale actor (index no longer registered, destroyed, or from a torn-down world) is refused before the
    // slot value matters.
    CHECK(ent_gate(false, 0x00000250'12345670ull, span) == EntSkip::not_live, "ent gate: stale actor");
    CHECK(ent_gate(false, 0, span) == EntSkip::not_live, "ent gate: stale actor with empty slot");
}

static void t_ent_skip_log()
{
    using namespace s2n_nd;
    EntSkipLog l;
    CHECK(l.first(7, EntSkip::noncanonical), "ent log: first skip of an epoch is logged");
    CHECK(!l.first(7, EntSkip::noncanonical), "ent log: same reason, same epoch is silent");
    CHECK(l.first(7, EntSkip::not_live), "ent log: another reason still logs once");
    CHECK(!l.first(7, EntSkip::not_live), "ent log: and then stays silent");
    CHECK(l.first(8, EntSkip::noncanonical), "ent log: a new world epoch logs again");
    CHECK(l.first(8, EntSkip::not_live), "ent log: reasons are forgotten with the epoch");
    CHECK(!l.first(8, EntSkip::noncanonical), "ent log: silent again inside the new epoch");
    CHECK(l.first(7, EntSkip::noncanonical), "ent log: returning to an older epoch is a change too");
}

int main()
{
    t_ent_gate();
    t_ent_skip_log();
    t_nd_host_id();
    t_nd_per_view();
    t_client_hardening();
    t_vendor_authority();
    t_visual_polish_and_gates();
    t_l1_rows();
    t_zomb_fake();
    t_deadpos();
    t_nl_name();
    t_dead_swap();
    t_hotdead();
    t_deadkeep();
    t_deadall();
    t_far();
    t_cpscale();
    t_fd();
    t_fd_review();
    t_fdfull();
    t_qg();
    t_pick();
    t_hdr();
    t_vend();
    t_assemble();
    t_aggro();
    t_bandwidth();
    t_secat();
    t_vend_latch();
    t_dead_audio();
    t_recovery();
    t_probe_cache();
    t_kin_lunge();
    t_drift_top();
    t_corpse_remake_gates();
    std::printf("END ok=%d fail=%d\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
