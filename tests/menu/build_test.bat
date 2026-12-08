@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /MD /I..\..\src /Foout\ /Feout\test_menu.exe test_menu.cpp ..\..\src\s2r_net.cpp ws2_32.lib
if errorlevel 1 exit /b 1
out\test_menu.exe
exit /b %errorlevel%
