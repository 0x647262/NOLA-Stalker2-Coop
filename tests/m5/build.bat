@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist build mkdir build
cl /nologo /std:c++20 /EHsc /W3 /Fo:build\ /Fe:build\test_world.exe test_world.cpp ..\..\src\s2m_world.cpp || exit /b 1
