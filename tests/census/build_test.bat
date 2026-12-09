@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_census.exe test_census.cpp -- ..\..\data out
