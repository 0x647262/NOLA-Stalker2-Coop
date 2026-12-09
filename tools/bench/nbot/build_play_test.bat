@echo off
setlocal
call "%~dp0..\..\..\tests\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
set O=%TEMP%\nbot_play_test
if not exist %O% mkdir %O%
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /O2 /Fo%O%\ /Fe%O%\test_nbot_play.exe test_nbot_play.cpp
if errorlevel 1 exit /b 1
%O%\test_nbot_play.exe quest_goals.tsv
if errorlevel 1 exit /b 1
if exist "C:\modding\s2dev\plugins\s2dev_api.h" (
    cl /nologo /utf-8 /O2 /MT /EHsc /std:c++latest /DWIN32_LEAN_AND_MEAN /DNOMINMAX /IC:\modding\s2dev\plugins /IC:\modding\s2dev\plugins\nbot /LD nbot.cpp /Fo%O%\ /Fe%O%\nbot_check.dll
)
exit /b %errorlevel%
