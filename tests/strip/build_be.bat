@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out_be mkdir out_be
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout_be\ /Feout_be\test_strip_be.exe test_strip_be.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_savefile.cpp ..\..\src\s2m_wsplice.cpp || exit /b 1
out_be\test_strip_be.exe D:\modding\tools\repak\oo2core_9_win64.dll D:\modding\offline\testsave\be_26123434 D:\modding\offline\testsave\be_sav_26123434
exit /b %errorlevel%
