@echo off
call "%~dp0..\_cl_test.cmd" --no-run "%~dp0" out\test_buildchk.exe /DNOMINMAX /DWIN32_LEAN_AND_MEAN test_buildchk.cpp ..\..\src\s2x_buildchk.cpp
