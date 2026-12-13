#pragma once

extern "C"
{
    // Host quest log state of `quest`: 0 no journal entry (not started), 1 started and running, 2 finished, failed
    // or cancelled. Defined in s2m_quest_host.cpp.
    int s2m_quest_journal_state(const char *quest);
    // Host only, game thread: the conversation partner is a mission speaker that is not a vendor and still has a
    // quest that is not finished. Defined in s2m_gather.cpp.
    bool s2m_gather_quest_talk();
}
