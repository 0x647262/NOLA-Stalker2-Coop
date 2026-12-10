@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /Fe:test_session.exe test_session.cpp ..\..\src\s2m_session.cpp || exit /b 1
"%CD%\test_session.exe" || exit /b 1
cl /nologo /c /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /Fo:x0_check.obj ..\..\src\s2m_session_x0.cpp || exit /b 1
del *.obj test_session.exe
