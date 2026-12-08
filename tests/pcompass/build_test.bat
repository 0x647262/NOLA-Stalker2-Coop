@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /wd4100 /O2 /I..\..\src /Foout\ /Feout\test_pcompass.exe test_pcompass.cpp
if errorlevel 1 exit /b 1
out\test_pcompass.exe
exit /b %errorlevel%
