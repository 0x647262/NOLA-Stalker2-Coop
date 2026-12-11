@echo off
rem Offline fixtures come from NOLA_OFFLINE_DIR; see tests/README.md.
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out_be mkdir out_be
if not defined NOLA_OFFLINE_DIR (
    echo ERROR: NOLA_OFFLINE_DIR is not set - offline fixtures root, see tests/README.md 1>&2
    exit /b 2
)
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout_be\ /Feout_be\test_savefile_be.exe test_savefile_be.cpp ..\..\src\s2m_savefile.cpp ..\..\src\s2m_strip.cpp || exit /b 1
out_be\test_savefile_be.exe "%NOLA_OFFLINE_DIR%\testsave\be_26123434" be_expect.tsv
exit /b %errorlevel%
