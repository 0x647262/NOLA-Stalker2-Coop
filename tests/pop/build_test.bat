@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\pop_test.exe test_pop.cpp ..\..\src\s2m_pop.cpp
