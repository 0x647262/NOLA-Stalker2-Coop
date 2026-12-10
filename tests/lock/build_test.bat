@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /D S2M_LOCK_TEST /I..\..\src /Fo:out\ /Fe:out\test_lock.exe test_lock.cpp ..\..\src\s2m_lock.cpp ..\..\src\s2m_pop.cpp
