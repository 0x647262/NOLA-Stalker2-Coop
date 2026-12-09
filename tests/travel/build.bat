@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
set OUT=%~dp0out
if not exist %OUT% mkdir %OUT%
cd /d %~dp0
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /permissive- /I..\..\src /Fo%OUT%\ /Fe%OUT%\test_travel.exe test_travel.cpp ..\..\src\s2m_travel.cpp || exit /b 1
%OUT%\test_travel.exe
