#pragma once
#include <cstdint>
#include <set>
#include <string>

namespace s2m_qbranch
{
int force(const std::string &node, const std::string &q, const std::string &pin, bool fin, std::string &err);
bool has(const std::string &phrase);
bool pick(const std::string &phrase, std::string &err);
bool pick_busy();
int trig_enter(const std::string &guid, uint64_t pawn, std::string &info, int mode = 0);
void trig_hold_set(const std::set<std::string> &guids);
bool dlg_active();
bool close_active_dlg();
bool skip_dialog_line();
bool has_shown_answers();
} // namespace s2m_qbranch

extern "C"
{
    bool s2m_qbranch_dlg_active();
    bool s2m_qbranch_close_active_dlg();
}
