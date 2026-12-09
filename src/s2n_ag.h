#pragma once
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <Windows.h>

namespace s2n_ag
{
struct AgData
{
    volatile uint32_t tid;
    volatile uint8_t on;
    uint8_t pad[3];
    volatile LONG hits;
    uint32_t pad2;
    volatile uint32_t tidx[3];
};
constexpr int kAgTids = 4;
struct AgEmit
{
    uint8_t *p;
    void b(std::initializer_list<uint8_t> v)
    {
        for (uint8_t x : v)
            *p++ = x;
    }
    void rel(const uint8_t *t, int tail = 0)
    {
        int32_t r = (int32_t)(t - (p + 4 + tail));
        std::memcpy(p, &r, 4);
        p += 4;
    }
    uint8_t *j8()
    {
        *p++ = 0;
        return p - 1;
    }
    void at(uint8_t *d)
    {
        *d = (uint8_t)(p - (d + 1));
    }
};
struct AgStubs
{
    uint8_t *a;
    uint8_t *b;
    uint8_t *c;
};

uint8_t *ag_tid_at(AgData *d, int k);
void ag_set(AgData *d, const uint32_t *ids, int n);
AgStubs ag_emit(uint8_t *st, uint8_t *base, AgData *d);
} // namespace s2n_ag
