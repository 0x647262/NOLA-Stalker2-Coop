#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "s2n_ag.h"

namespace s2n_ag
{
uint8_t *ag_tid_at(AgData *d, int k)
{
    return k == 0 ? reinterpret_cast<uint8_t *>(const_cast<uint32_t *>(&d->tid))
                  : reinterpret_cast<uint8_t *>(const_cast<uint32_t *>(&d->tidx[k - 1]));
}

void ag_set(AgData *d, const uint32_t *ids, int n)
{
    if (n <= 0)
    {
        d->on = 0;
        MemoryBarrier();
        d->tid = 0xFFFFFFFFu;
        for (int k = 0; k < kAgTids - 1; ++k)
            d->tidx[k] = 0xFFFFFFFFu;
        return;
    }
    d->on = 0;
    MemoryBarrier();
    d->tid = ids[0];
    for (int k = 1; k < kAgTids; ++k)
        d->tidx[k - 1] = ids[k < n ? k : 0];
    MemoryBarrier();
    d->on = 1;
}

AgStubs ag_emit(uint8_t *st, uint8_t *base, AgData *d)
{
    uint8_t *Pid = base + 0x9eda140;
    uint8_t *on = reinterpret_cast<uint8_t *>(const_cast<uint8_t *>(&d->on));
    uint8_t *hits = reinterpret_cast<uint8_t *>(const_cast<LONG *>(&d->hits));
    AgEmit e{st};
    AgStubs s{};
    s.a = e.p;
    e.b({0x3B, 0x05});
    e.rel(Pid);
    e.b({0x0F, 0x84});
    e.rel(base + 0xaeefbe);
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *aNo = e.j8();
    for (int k = 0; k < kAgTids; ++k)
    {
        e.b({0x3B, 0x05});
        e.rel(ag_tid_at(d, k));
        e.b({0x0F, 0x84});
        e.rel(base + 0xaeefbe);
    }
    e.at(aNo);
    e.b({0xE9});
    e.rel(base + 0xaeea4f);
    s.b = e.p;
    e.b({0x44, 0x8B, 0x25});
    e.rel(Pid);
    e.b({0x66, 0x45, 0x0F, 0x57, 0xFF});
    e.b({0x44, 0x39, 0xE7});
    e.b({0x0F, 0x84});
    e.rel(base + 0xaeec19);
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *bNp = e.j8();
    uint8_t *bHit[kAgTids - 1];
    for (int k = 0; k < kAgTids - 1; ++k)
    {
        e.b({0x3B, 0x3D});
        e.rel(ag_tid_at(d, k));
        e.b({0x74});
        bHit[k] = e.j8();
    }
    e.b({0x3B, 0x3D});
    e.rel(ag_tid_at(d, kAgTids - 1));
    e.b({0x75});
    uint8_t *bNp2 = e.j8();
    for (uint8_t *h : bHit)
        e.at(h);
    e.b({0xF0, 0xFF, 0x05});
    e.rel(hits);
    e.b({0xE9});
    e.rel(base + 0xaeec19);
    e.at(bNp);
    e.at(bNp2);
    e.b({0x66, 0x45, 0x0F, 0x28, 0xF8});
    e.b({0xE9});
    e.rel(base + 0xaeec19);
    s.c = e.p;
    e.b({0x31, 0xC0, 0x44, 0x39, 0xE7});
    e.b({0x74});
    uint8_t *c1 = e.j8();
    e.b({0x80, 0x3D});
    e.rel(on, 1);
    e.b({0x00});
    e.b({0x74});
    uint8_t *c0a = e.j8();
    uint8_t *cHit[kAgTids - 1];
    for (int k = 0; k < kAgTids - 1; ++k)
    {
        e.b({0x3B, 0x3D});
        e.rel(ag_tid_at(d, k));
        e.b({0x74});
        cHit[k] = e.j8();
    }
    e.b({0x3B, 0x3D});
    e.rel(ag_tid_at(d, kAgTids - 1));
    e.b({0x75});
    uint8_t *c0b = e.j8();
    e.at(c1);
    for (uint8_t *h : cHit)
        e.at(h);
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
    uint8_t *dHit[kAgTids - 1];
    for (int k = 0; k < kAgTids - 1; ++k)
    {
        e.b({0x3B, 0x0D});
        e.rel(ag_tid_at(d, k));
        e.b({0x74});
        dHit[k] = e.j8();
    }
    e.b({0x3B, 0x0D});
    e.rel(ag_tid_at(d, kAgTids - 1));
    e.b({0x75});
    uint8_t *d0b = e.j8();
    e.at(d1);
    for (uint8_t *h : dHit)
        e.at(h);
    e.b({0xB2, 0x01});
    e.at(d0a);
    e.at(d0b);
    e.b({0xE9});
    e.rel(base + 0xaeecfc);
    return s;
}
} // namespace s2n_ag
