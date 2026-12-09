@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_override_pos.exe test_override_pos.cpp ..\..\src\s2m_wsplice.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_savefile.cpp
