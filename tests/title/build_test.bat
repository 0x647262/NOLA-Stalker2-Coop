@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /I..\..\src /Foout\ /Feout\test_title.exe test_title.cpp
if errorlevel 1 exit /b 1
out\test_title.exe ..\..\assets\nola_title.png
exit /b %errorlevel%
