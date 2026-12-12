#pragma once
#include <cstdint>
#include <string>

namespace s2m_ixtap
{
using Probe = std::string (*)();
using Gate = bool (*)();
bool install(Probe p);
// Registers an interact gate (idempotent, up to a small fixed number). A press is blocked when any gate returns true.
void add_gate(Gate g);
void skip_gate(Gate g);
bool take(std::string &actor);
uint64_t peek(std::string &actor);
std::string stat();
} // namespace s2m_ixtap
