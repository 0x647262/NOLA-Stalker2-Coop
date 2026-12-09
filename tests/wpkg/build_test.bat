@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /wd4100 /O2 /I..\..\src /Foout\ /Feout\test_wpkg.exe test_wpkg.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
if "%~1"=="" (out\test_wpkg.exe "%~dp0fixtures\host_save.sav") else (out\test_wpkg.exe %1)
if errorlevel 1 exit /b 1
exit /b 0
