@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /O2 /I..\..\src /Foout\ /Feout\test_strip.exe test_strip.cpp ..\..\src\s2m_strip.cpp || exit /b 1
out\test_strip.exe D:\modding\offline\s1\port\oracle %*
exit /b %errorlevel%
