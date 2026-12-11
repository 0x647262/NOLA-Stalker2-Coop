#include "s2m_bodies_logic.h"
#include "s2m_travel.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace lg = m01::lg;

static int fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
}

static std::vector<uint64_t> addrs(std::initializer_list<uint64_t> v)
{
    return std::vector<uint64_t>(v);
}

int main()
{
    // In-world NPC dialogue is reported as a cinematic by the travel module, but only a camera
    // takeover may hide/park the talking peer's body.
    check(!s2t::cine_kind_camera("d"), "dialog kind does not park the puppet");
    check(s2t::cine_kind_camera("c"), "camera takeover still parks the puppet");
    check(s2t::cine_kind_camera(""), "an unset kind defaults to the camera path");

    // A weapon rebuild installs fresh mesh components; the count can stay identical while every
    // address changes, and those new meshes are still visible beside the downed body.
    const std::vector<uint64_t> old =
        addrs({100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200, 1300, 1400});
    std::vector<uint64_t> rebuilt = old;
    for (uint64_t &a : rebuilt)
        a += 0x10000;
    check(old.size() == rebuilt.size(), "rebuild keeps the component count");
    check(lg::wpn_addrs_changed(old, rebuilt), "same count with new addresses re-applies the hide");
    check(!lg::wpn_addrs_changed(old, old), "the same component set is not re-hidden every tick");
    check(lg::wpn_addrs_changed(old, addrs({100, 200})), "a shorter set re-applies the hide");
    check(lg::wpn_addrs_changed(addrs({100, 200}), old), "a longer set re-applies the hide");
    check(lg::wpn_addrs_changed(addrs({100, 200}), addrs({200, 100})), "a reordered set re-applies the hide");

    // The per-tick cache stores a signature instead of a count, so two rebuilds with the same count
    // are told apart by their addresses.
    check(lg::wpn_addr_sig(old) != lg::wpn_addr_sig(rebuilt), "address signature tracks a rebuild");
    check(lg::wpn_addr_sig(old) == lg::wpn_addr_sig(old), "address signature is stable");
    check(lg::wpn_addr_sig({}) != 0, "the empty set never collides with the uninitialized cache");
    check(lg::wpn_addr_sig(addrs({1})) != lg::wpn_addr_sig(addrs({1, 0})), "the count joins the signature");

    // KObjHolsterFlags: bit 0x20 is the hub/safe-zone lock and the low two bits the holstered state.
    // Either one means the peer's hands are empty and no cached weapon mesh may stay drawn.
    check(lg::hr_safe_flags(0x20), "safe-zone equipment lock reports empty hands");
    check(lg::hr_safe_flags(0x23), "safe lock plus holster reports empty hands");
    check(lg::hr_safe_flags(0x03), "holstered state reports empty hands");
    check(!lg::hr_safe_flags(0), "drawn weapon is not a safe state");
    check(!lg::hr_safe_flags(0x01), "only one holster bit is not the holstered state");
    check(!lg::hr_safe_flags(0x02), "only one holster bit is not the holstered state");
    check(!lg::hr_safe_flags(-1), "an unreadable record is not a safe state");

    // The owning peer explicitly reported eqtype == 0 with no weapon mesh: nothing should be drawn,
    // even though a previous weapon string is cached for the relax path.
    check(!lg::peer_relax(true, false, true, true), "holstered eqtype=0 with flags=3 draws empty hands");
    check(!lg::peer_relax(true, true, false, true), "blocked equip actions draw empty hands");
    check(!lg::peer_relax(true, false, false, false), "no cached weapon means nothing to replay");
    check(!lg::peer_relax(false, false, false, true), "a live weapon is not the relax path");
    check(lg::peer_relax(true, false, false, true), "an ordinary holster still replays the cached weapon");

    std::printf("t5vis: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
