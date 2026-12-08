@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /I..\..\src /I..\..\tools\bench\nbot /Foout\ /Feout\test_nbot_scene.exe test_nbot_scene.cpp
if errorlevel 1 exit /b 1
out\test_nbot_scene.exe ..\..\tools\bench\scenes
exit /b %errorlevel%
