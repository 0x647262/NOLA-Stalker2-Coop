@echo off
setlocal
set "_ROOT=%~dp0"
set "_RUN=1"
if "%~1"=="--no-run" (
  set "_RUN=0"
  shift /1
)
set "_DIR=%~1"
set "_EXE=%~2"
shift /1
shift /1
call "%_ROOT%_vsenv.cmd" || exit /b 1
cd /d "%_DIR%" || exit /b 1
if not exist out mkdir out
for %%F in ("%_EXE%") do set "_OBJ=%%~nF"
if not exist "out\%_OBJ%" mkdir "out\%_OBJ%"
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
set "_ARGS="
set "_RARGS="
:collect
if "%~1"=="" goto :compile
if "%~1"=="--" (
  shift /1
  goto :collect_run
)
set "_A=%~1"
if "%_A:~0,1%"=="/" (
  set "_ARGS=%_ARGS% %_A%"
) else (
  set "_ARGS=%_ARGS% "%_A%""
)
shift /1
goto :collect
:collect_run
if "%~1"=="" goto :compile
set "_RARGS=%_RARGS% "%~1""
shift /1
goto :collect_run
:compile
cl /nologo /utf-8 /std:c++latest /EHsc /W4 %_MP% %_OPT% /I..\..\src /Fo:out\%_OBJ%\ /Fe:%_EXE% %_ARGS% || exit /b 1
if "%_RUN%"=="1" (
  "%_EXE%"%_RARGS% || exit /b 1
)
exit /b 0
