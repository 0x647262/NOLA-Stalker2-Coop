@echo off
call "%~dp0..\_cl_test.cmd" --no-run "%~dp0" out\test_wsock.exe test_wsock.cpp
