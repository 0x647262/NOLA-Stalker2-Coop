#pragma once
#include "s2x_istate.h"

#include <cstdint>
#include <string>
#include <vector>

namespace s2x_isn
{
auto ready() -> bool;
auto groundCtr(uintptr_t actor) -> uintptr_t;
auto pawnCtr(uint64_t pawn) -> uintptr_t;
auto eq_uids(uintptr_t pawn, uint32_t ids[17]) -> bool;
auto is_quest_item(uint32_t uid) -> bool;
auto list(uintptr_t ctr, bool takeOnly, bool state, std::vector<s2x_is::Inst> &out) -> bool;
auto capture(uint32_t uid, s2x_is::IState &out) -> bool;
auto create(uintptr_t ctr, const s2x_is::IState &st, long long n, uint32_t &uid) -> bool;
auto remove(uintptr_t ctr, uint32_t uid, long long n, long long &done) -> bool;
auto apply(uint32_t uid, const s2x_is::IState &st, std::string &how) -> bool;
auto spawn(const s2x_is::IState &st, double x, double y, double z, uint32_t &uid) -> bool;
struct HeldWpn
{
    std::string sid;
    std::string ammoSid;
    uint8_t ammoType = 0;
    uint8_t cal = 0;
    int rounds = 0;
    uint8_t mode = 0;
    float dur = 0.f;
    bool hasAmmo = false;
    bool suppressed = false;
};
auto held_weapon(uintptr_t pawn, const std::string &handSid, HeldWpn &out) -> bool;
} // namespace s2x_isn

extern "C"
{
    bool s2x_isn_create_in_pawn(uint64_t pawn, const std::string *sid, uint32_t *uid);
    bool s2x_isn_is_quest_item(uint32_t uid);
    bool s2x_isn_remove_in_pawn(uint64_t pawn, const std::string *sid, int count, int *done);
    bool s2x_isn_pawn_quest_sids(uint64_t pawn, std::vector<std::string> *out);
}
