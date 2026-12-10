@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_vault_timeline.exe /wd4100 test_vault_timeline.cpp ..\..\src\s2m_vault.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp
