@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist out mkdir out
cl /nologo /utf-8 /std:c++latest /EHsc /W3 /O2 /I..\..\src /Fo:out\ /Fe:out\dr_sim.exe dr_sim.cpp
