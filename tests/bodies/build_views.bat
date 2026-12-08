@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /I..\..\src /Fo:out\ /Fe:out\test_views.exe test_views.cpp || exit /b 1
out\test_views.exe
