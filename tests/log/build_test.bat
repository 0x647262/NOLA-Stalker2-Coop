@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0
if not exist out mkdir out
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout\ /Feout\log_test.exe log_test.cpp || exit /b 1
out\log_test.exe || exit /b 1
