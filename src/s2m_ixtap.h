#pragma once
#include <cstdint>
#include <string>

namespace s2m_ixtap
{
using Probe = std::string (*)();
using Gate = bool (*)();
bool install(Probe p);
// True once the interact-press detour is hooked.
bool installed();
// Observer of a tap that has a target. It runs on the game thread just before the game acts on the tap
// (post == false) and right after (post == true). It does not run for a tap a gate blocked.
using TapObserver = void (*)(bool post, const std::string &actor);
void set_observer(TapObserver o);
// GetTickCount64 of the last hold press (not release) that reached the game's hold input unit unblocked; 0 if none.
uint64_t last_hold_press_ms();
// Registers an interact gate (idempotent, up to a small fixed number). A press is blocked when any gate returns true.
void add_gate(Gate g);
void skip_gate(Gate g);
bool take(std::string &actor);
uint64_t peek(std::string &actor);
std::string stat();
} // namespace s2m_ixtap
