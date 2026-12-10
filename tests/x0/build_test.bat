@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
rc /nologo /fo out\s2x_data.res ..\..\src\s2x_data.rc
if errorlevel 1 exit /b 1
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /wd4100 /MP %_OPT% /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I..\..\src /Foout\ /Feout\test_x0.exe test_x0.cpp stubs.cpp ..\..\src\s2x_flags.cpp ..\..\src\s2x_bridge.cpp ..\..\src\s2x_io.cpp ..\..\src\s2x_sched.cpp ..\..\src\s2m_oodle.cpp out\s2x_data.res user32.lib
exit /b %errorlevel%
