#pragma once
#include "s2x_modsub_logic.h"
#include <vector>

namespace x0::modsub
{
void init();
void arm_client_load_guard();
void disarm_client_load_guard();
bool capture_all(std::vector<Entry> &out);
void restore_all(const std::vector<Entry> &saved);
} // namespace x0::modsub
