@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_pid.exe /wd4100 test_pid.cpp ..\..\src\s2m_pid.cpp
