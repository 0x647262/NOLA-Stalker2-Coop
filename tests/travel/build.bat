@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
set OUT=%~dp0out
if not exist %OUT% mkdir %OUT%
cd /d %~dp0
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /permissive- %_MP% %_OPT% /I..\..\src /Fo%OUT%\ /Fe%OUT%\test_travel.exe test_travel.cpp ..\..\src\s2m_travel.cpp || exit /b 1
%OUT%\test_travel.exe
