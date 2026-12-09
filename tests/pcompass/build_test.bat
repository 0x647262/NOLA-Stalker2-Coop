@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_pcompass.exe /wd4100 test_pcompass.cpp
