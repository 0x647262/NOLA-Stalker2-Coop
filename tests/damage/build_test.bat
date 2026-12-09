@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_damage.exe test_damage.cpp ..\..\src\s2m_damage.cpp -- --selftest ..\..\data
