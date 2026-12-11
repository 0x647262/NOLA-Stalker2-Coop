@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist out mkdir out
if not exist out\shared mkdir out\shared
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /c /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /DS2M_CONSOLE_PURE /I..\..\src /I. /Fo:out\shared\ fake_or.cpp ..\..\src\s2m_wshot.cpp
if errorlevel 1 exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /DS2M_CONSOLE_PURE /I..\..\src /I. /Fo:out\ /Fe:out\test_orphans.exe test_orphans.cpp out\shared\fake_or.obj out\shared\s2m_wshot.obj ..\..\src\s2m_aiwatch.cpp ..\..\src\s2m_console.cpp
if errorlevel 1 exit /b 1
out\test_orphans.exe console
if errorlevel 1 exit /b 1
if /i "%~1"=="console-only" exit /b 0
if not exist out\ply mkdir out\ply
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /DS2M_CONSOLE_PURE /I..\..\src /I. /Fo:out\ply\ /Fe:out\test_ply.exe test_ply.cpp out\shared\fake_or.obj out\shared\s2m_wshot.obj
if errorlevel 1 exit /b 1
out\test_ply.exe
if errorlevel 1 exit /b 1
