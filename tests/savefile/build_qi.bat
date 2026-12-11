@echo off
rem Synthetic QuestItem splice checks; no NOLA_OFFLINE_DIR fixtures required.
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_savefile_qi.exe test_savefile_qi.cpp ..\..\src\s2m_savefile.cpp
