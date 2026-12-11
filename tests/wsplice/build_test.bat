@echo off
rem Offline fixtures come from NOLA_OFFLINE_DIR; see tests/README.md.
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
if not defined NOLA_OFFLINE_DIR (
    echo ERROR: NOLA_OFFLINE_DIR is not set - offline fixtures root, see tests/README.md 1>&2
    exit /b 2
)
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Foout\ /Feout\test_wsplice.exe test_wsplice.cpp ..\..\src\s2m_wsplice.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
out\test_wsplice.exe "%NOLA_OFFLINE_DIR%\s1\reA\dec" "%NOLA_OFFLINE_DIR%\s1\s1c_oracle" pairs.txt %*
exit /b %errorlevel%
