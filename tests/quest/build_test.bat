@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /O2 /DS2M_QUEST_STANDALONE /I..\..\src /Foout\ /Feout\test_quest.exe test_quest.cpp ..\..\src\s2m_quest.cpp
if errorlevel 1 exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I..\..\src /c ..\..\src\s2m_quest.cpp /Foout\s2m_quest_x0.obj
exit /b %errorlevel%
