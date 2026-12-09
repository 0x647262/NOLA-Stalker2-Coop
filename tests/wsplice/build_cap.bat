@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_cap.exe test_cap.cpp ..\..\src\s2m_wsplice.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_savefile.cpp
