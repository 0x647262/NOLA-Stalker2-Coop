@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
cl /nologo /utf-8 /std:c++latest /EHsc /W3 /Fe:test_session.exe test_session.cpp ..\..\src\s2m_session.cpp || exit /b 1
"%CD%\test_session.exe" || exit /b 1
cl /nologo /c /utf-8 /std:c++latest /EHsc /W3 /Fo:x0_check.obj ..\..\src\s2m_session_x0.cpp || exit /b 1
del *.obj test_session.exe
