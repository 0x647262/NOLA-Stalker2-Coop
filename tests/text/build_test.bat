@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /MD /I..\..\src /Foout\ /Feout\test_text.exe test_text.cpp
if errorlevel 1 exit /b 1
out\test_text.exe
exit /b %errorlevel%
