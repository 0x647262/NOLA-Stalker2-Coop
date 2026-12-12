#pragma once

extern "C"
{
    // Host quest log state of `quest`: 0 no journal entry (not started), 1 started and running, 2 finished, failed
    // or cancelled. Defined in s2m_quest_host.cpp.
    int s2m_quest_journal_state(const char *quest);
}
