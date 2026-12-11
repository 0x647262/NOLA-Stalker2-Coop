@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist build mkdir build
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /DS2M_QUEST_STANDALONE /I..\..\src /c /Fo:build\ ..\..\src\s2m_quest_host.cpp ..\..\src\s2m_quest_client.cpp || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /I..\..\src /Fo:build\ /Fe:build\test_world.exe test_world.cpp ..\..\src\s2m_world.cpp build\s2m_quest_host.obj build\s2m_quest_client.obj || exit /b 1
build\test_world.exe selftest ..\..\data || exit /b 1
