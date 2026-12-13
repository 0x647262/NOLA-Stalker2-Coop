#pragma once
#include <cstdint>
#include <string>

// Spoken-line tap, defined in s2m_audio.cpp.
extern "C"
{
    void s2m_audio_vo_tap(int on);
    void s2m_audio_vo_mirror(int on);
    int s2m_audio_vo_next(uint64_t *cursor, uint32_t *id, uint64_t *obj, uint64_t *at);
}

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
