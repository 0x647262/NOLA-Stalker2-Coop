@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out_be mkdir out_be
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout_be\ /Feout_be\test_wsplice_be.exe test_wsplice_be.cpp ..\..\src\s2m_wsplice.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
out_be\test_wsplice_be.exe D:\modding\tools\repak\oo2core_9_win64.dll D:\modding\offline\testsave\be_sav_26123434 c_33E3AF57.sav h_323723C1.sav h_BD2F5F99.sav
exit /b %errorlevel%
