@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d %~dp0..\..\src
set PHR=
if exist ..\cppbuild\Output\_deps\polyhook2-src set PHR=..\cppbuild\Output\_deps
if not defined PHR if exist ..\cppbuild\OutFast\_deps\polyhook2-src set PHR=..\cppbuild\OutFast\_deps
if not defined PHR if defined NOLA_BUILD_DIR if exist "%NOLA_BUILD_DIR%\_deps\polyhook2-src" set "PHR=%NOLA_BUILD_DIR%\_deps"
if not defined PHR if exist "%USERPROFILE%\modding\cpp\cppbuild-local\Output\_deps\polyhook2-src" set "PHR=%USERPROFILE%\modding\cpp\cppbuild-local\Output\_deps"
if not defined PHR for /d %%k in (D:\modding\cpp\ue4ss_cache\*) do if not defined PHR if exist "%%k\Output\_deps\polyhook2-src" set PHR=%%k\Output\_deps
set PH=
if defined PHR set PH=/I"%PHR%\polyhook2-src" /I"%PHR%\polyhook2-src\asmjit\src" /I"%PHR%\polyhook2-src\asmtk\src" /I"%PHR%\zydis-src\include" /I"%PHR%\zydis-src\dependencies\zycore\include" /DZYDIS_STATIC_BUILD /DZYCORE_STATIC_BUILD /DASMJIT_STATIC
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /c /I. %PH% /Fo%TEMP%\ s2m_world_x0.cpp s2m_world.cpp
