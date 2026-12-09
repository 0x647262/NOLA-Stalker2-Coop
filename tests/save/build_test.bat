@echo off
call "%~dp0..\_cl_test.cmd" --no-run "%~dp0" out\test_save.exe /wd4100 /DS2M_SAVE_TEST test_save.cpp ..\..\src\s2m_save.cpp
