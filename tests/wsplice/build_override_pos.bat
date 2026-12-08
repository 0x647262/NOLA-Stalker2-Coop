@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /std:c++20 /EHsc /W4 /O2 /I..\..\src /Foout\ /Feout\test_override_pos.exe test_override_pos.cpp ..\..\src\s2m_wsplice.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
out\test_override_pos.exe
exit /b %errorlevel%
