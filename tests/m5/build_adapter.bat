@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0..\..\src
cl /nologo /std:c++20 /EHsc /W4 /c /I. /Fo%TEMP%\ s2m_world_x0.cpp s2m_world.cpp
