@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /DS2M_QUEST_STANDALONE /I..\..\src /Foout\ /Feout\test_quest.exe test_quest.cpp ..\..\src\s2m_quest_host.cpp ..\..\src\s2m_quest_client.cpp
if errorlevel 1 exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I..\..\src /c ..\..\src\s2m_quest_host.cpp ..\..\src\s2m_quest_client.cpp /Foout\
if errorlevel 1 exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout\ /Feout\test_solo_logic.exe test_solo_logic.cpp
if errorlevel 1 exit /b 1
out\test_solo_logic.exe
exit /b %errorlevel%
