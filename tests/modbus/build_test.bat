@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_modbus.exe /wd4100 /I..\..\include test_modbus.cpp ..\..\src\s2x_modbus.cpp
