@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist out mkdir out
cl /nologo /std:c++17 /EHsc /W4 /Fo:out\ /Fe:out\pop_test.exe test_pop.cpp ..\..\src\s2m_pop.cpp || exit /b 1
out\pop_test.exe
