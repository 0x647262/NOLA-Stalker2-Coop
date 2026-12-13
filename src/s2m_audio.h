#pragma once
#include <string>

namespace s2m_audio
{
void db_note_local_det(bool on);
void db_note_local_art_inspect(bool on);
std::string out_db();
// Host: the mutant vocal events (roars, screams, howls, growls, barks) to mirror, as the "NV" snapshot part.
std::string out_mv();
void db_frame();
void db_log_10s(double now);
} // namespace s2m_audio
