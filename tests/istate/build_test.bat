@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_istate.exe /wd4100 test_istate.cpp ..\..\src\s2x_istate.cpp
