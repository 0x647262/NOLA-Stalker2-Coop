@echo off
set PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist out mkdir out
cl /nologo /utf-8 /std:c++20 /EHsc /O1 /W4 /I..\..\src /Fo:out\ /Fe:out\test_damage.exe test_damage.cpp ..\..\src\s2m_damage.cpp || exit /b 1
out\test_damage.exe --selftest ..\..\data
exit /b %errorlevel%
