@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0..\..\src
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /c /I. /Fo%TEMP%\ s2m_world_x0.cpp s2m_world.cpp
