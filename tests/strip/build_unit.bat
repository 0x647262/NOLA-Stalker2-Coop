@echo off
rem Synthetic save schema checks; no NOLA_OFFLINE_DIR fixtures required.
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_strip_unit.exe test_strip.cpp ..\..\src\s2m_strip.cpp -- --unit
