@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
setlocal enabledelayedexpansion
cd /d "%~dp0"
if not exist build mkdir build
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
for %%t in (mc gait mab dsdrop look qobj lockbehind l1 bin npc wpn hand) do (
  set "_EXTRA="
  if "%%t"=="mc" set "_EXTRA=..\..\src\s2n_ag.cpp"
  if "%%t"=="bin" set "_EXTRA=..\..\src\s2r_bin.cpp"
  cl /nologo /utf-8 /std:c++latest /EHsc /W3 %_MP% %_OPT% /Fo:build\ /Fe:build\test_nat_%%t.exe test_nat_%%t.cpp !_EXTRA! || exit /b 1
  build\test_nat_%%t.exe || exit /b 1
)
