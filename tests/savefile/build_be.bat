@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out_be mkdir out_be
cl /nologo /utf-8 /std:c++latest /EHsc /W4 /O2 /I..\..\src /Foout_be\ /Feout_be\test_savefile_be.exe test_savefile_be.cpp ..\..\src\s2m_savefile.cpp ..\..\src\s2m_strip.cpp || exit /b 1
out_be\test_savefile_be.exe D:\modding\offline\testsave\be_26123434 be_expect.tsv
exit /b %errorlevel%
