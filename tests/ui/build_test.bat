@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
if not exist out\shared mkdir out\shared
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /c /utf-8 /std:c++latest /EHsc /W4 /permissive- %_MP% %_OPT% /DNOMINMAX /I..\..\src /Foout\shared\ ..\..\src\s2x_uiq.cpp || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /permissive- %_MP% %_OPT% /DNOMINMAX /I..\..\src /Foout\ /Feout\test_uiq.exe test_uiq.cpp out\shared\s2x_uiq.obj || exit /b 1
out\test_uiq.exe || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /permissive- %_MP% %_OPT% /DNOMINMAX /I..\..\src /Foout\ /Feout\test_tutl.exe test_tutl.cpp out\shared\s2x_uiq.obj || exit /b 1
out\test_tutl.exe
