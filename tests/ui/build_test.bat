@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /permissive- /DNOMINMAX /I..\..\src /Foout\ /Feout\test_uiq.exe test_uiq.cpp ..\..\src\s2x_uiq.cpp || exit /b 1
out\test_uiq.exe || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /permissive- /DNOMINMAX /I..\..\src /Foout\ /Feout\test_tutl.exe test_tutl.cpp ..\..\src\s2x_uiq.cpp || exit /b 1
out\test_tutl.exe
