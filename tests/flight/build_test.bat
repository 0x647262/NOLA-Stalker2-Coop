@echo off
call "%~dp0..\_cl_test.cmd" --no-run "%~dp0" out\test_fr.exe /MD test_fr.cpp
