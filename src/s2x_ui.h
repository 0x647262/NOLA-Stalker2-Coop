#pragma once
#include <string_view>

namespace x0
{
void ui_top(std::string_view id, std::string_view text, double secs = 0);
void ui_top_clear(std::string_view id);
// Persistent top-right toast (multi-line text, right-aligned). Same lifetime rules as ui_top: updated in place, dropped
// on world change; secs <= 0 stays until cleared.
void ui_corner(std::string_view id, std::string_view text, double secs = 0);
void ui_corner_clear(std::string_view id);
} // namespace x0
