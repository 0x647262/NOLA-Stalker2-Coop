@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /MD /I..\..\src /Foout\ /Feout\test_fr.exe test_fr.cpp
if errorlevel 1 exit /b 1
exit /b 0
