@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout\ /Feout\test_savefile.exe test_savefile.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
set PY=C:\Users\USER\AppData\Roaming\uv\python\cpython-3.14.8-windows-x86_64-none\python.exe
set SPEC=D:\modding\offline\s1\reA
set ORC=D:\modding\offline\s1\s1c_oracle
"%PY%" -I oracle.py %SPEC% %SPEC%\dec %ORC% pairs.txt || exit /b 1
out\test_savefile.exe %SPEC%\dec %ORC% pairs.txt %*
exit /b %errorlevel%
