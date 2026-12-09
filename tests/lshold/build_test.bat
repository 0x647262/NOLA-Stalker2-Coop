@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_lshold.exe /wd4100 test_lshold.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp
