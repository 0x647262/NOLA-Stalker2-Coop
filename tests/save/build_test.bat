@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /wd4100 /O2 /DS2M_SAVE_TEST /I..\..\src /Foout\ /Feout\test_save.exe test_save.cpp ..\..\src\s2m_save.cpp
exit /b %errorlevel%
