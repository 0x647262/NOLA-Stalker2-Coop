@echo off
if defined VSCMD_VER exit /b 0
rem Locate a Visual Studio C++ toolchain instead of hard-coding an edition/year.
set "_VSDIR="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :fallback
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "_VSDIR=%%i"
if not defined _VSDIR goto :fallback
if exist "%_VSDIR%\VC\Auxiliary\Build\vcvars64.bat" goto :call
set "_VSDIR="
:fallback
for %%d in (
  "%ProgramFiles%\Microsoft Visual Studio\18\Community"
  "%ProgramFiles%\Microsoft Visual Studio\2022\Community"
  "%ProgramFiles%\Microsoft Visual Studio\2022\Professional"
  "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise"
  "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools"
  "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"
) do if not defined _VSDIR if exist "%%~d\VC\Auxiliary\Build\vcvars64.bat" set "_VSDIR=%%~d"
if not defined _VSDIR (
  echo No Visual Studio C++ toolchain found >&2
  exit /b 1
)
:call
call "%_VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
set "_VSDIR="
exit /b %errorlevel%
