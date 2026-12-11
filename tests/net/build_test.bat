@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
rem no arg: core + glue into out
rem core: out\net_tool.exe and out\test_sxpace.exe, runs test_sxpace
rem glue: out_glue\glue_test.exe only, isolated from out, no test_sxpace run
rem --if-missing in arg 1 or 2: skip the core build when out\net_tool.exe exists
set "_MODE=full"
set "_IFM="
for %%A in ("%~1" "%~2") do (
  if /i "%%~A"=="core" set "_MODE=core"
  if /i "%%~A"=="glue" set "_MODE=glue"
  if /i "%%~A"=="--if-missing" set "_IFM=1"
)
set "_OUT=out"
if "%_MODE%"=="glue" set "_OUT=out_glue"
set "_SKIP="
if defined _IFM if exist "out\net_tool.exe" set "_SKIP=1"
if defined _SKIP if "%_MODE%"=="core" exit /b 0
if not exist %_OUT% mkdir %_OUT%
if not exist %_OUT%\shared mkdir %_OUT%\shared
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /c /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src /Fo%_OUT%\shared\ ..\..\src\s2r_bin.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp || exit /b 1
if "%_MODE%"=="glue" goto glue
if defined _SKIP goto glue
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /Fo%_OUT%\ /Fe%_OUT%\net_tool.exe net_tool.cpp %_OUT%\shared\s2r_bin.obj %_OUT%\shared\s2r_net_relay.obj %_OUT%\shared\s2r_net_hub.obj %_OUT%\shared\s2r_net_bridge.obj ws2_32.lib || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src /Fo%_OUT%\ /Fe%_OUT%\test_sxpace.exe test_sxpace.cpp || exit /b 1
%_OUT%\test_sxpace.exe || exit /b 1
if "%_MODE%"=="core" exit /b 0
:glue
set "_BD="
if defined NOLA_BUILD_DIR if exist "%NOLA_BUILD_DIR%\_deps\polyhook2-src" set "_BD=%NOLA_BUILD_DIR%"
if not defined _BD if exist "..\..\cppbuild\Output\_deps\polyhook2-src" set "_BD=..\..\cppbuild\Output"
if not defined _BD if defined NOLA_BUILD_DIR if exist "%NOLA_BUILD_DIR%\_deps\polyhook2-src" set "_BD=%NOLA_BUILD_DIR%"
if not defined _BD if exist "%USERPROFILE%\modding\cpp\cppbuild-local\Output\_deps\polyhook2-src" set "_BD=%USERPROFILE%\modding\cpp\cppbuild-local\Output"
if not defined _BD (
  echo PolyHook2 build output not found; set NOLA_BUILD_DIR or build cppbuild\Output >&2
  exit /b 1
)
set PH=/I"%_BD%\_deps\polyhook2-src" /I"%_BD%\_deps\polyhook2-src\asmjit\src" /I"%_BD%\_deps\polyhook2-src\asmtk\src" /I"%_BD%\_deps\zydis-src\include" /I"%_BD%\_deps\zydis-src\dependencies\zycore\include" /DZYDIS_STATIC_BUILD /DZYCORE_STATIC_BUILD /DASMJIT_STATIC
set PHL="%_BD%\Game__Shipping__Win64\lib\PolyHook_2.lib" "%_BD%\Game__Shipping__Win64\lib\asmtk.lib" "%_BD%\Game__Shipping__Win64\lib\asmjit.lib" "%_BD%\Game__Shipping__Win64\lib\Zydis.lib" "%_BD%\Game__Shipping__Win64\lib\Zycore.lib"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src %PH% /Fo%_OUT%\ /Fe%_OUT%\glue_test.exe glue_test.cpp ..\..\src\s2r_x0.cpp %_OUT%\shared\s2r_bin.obj %_OUT%\shared\s2r_net_relay.obj %_OUT%\shared\s2r_net_hub.obj %_OUT%\shared\s2r_net_bridge.obj ws2_32.lib %PHL% || exit /b 1
