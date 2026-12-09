@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist build mkdir build
cl /nologo /utf-8 /std:c++latest /EHsc /W3 /Fo:build\ /Fe:build\test_world.exe test_world.cpp ..\..\src\s2m_world.cpp || exit /b 1
