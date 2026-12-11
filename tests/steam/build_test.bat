@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
rem no arg: full build into out (steam_test.exe and glue_steam_test.exe)
rem core: out\steam_test.exe only
rem glue: out_glue\glue_steam_test.exe only, isolated from out so it can run beside core
set "_OUT=out"
if /i "%~1"=="glue" set "_OUT=out_glue"
if not exist %_OUT% mkdir %_OUT%
if not exist %_OUT%\shared mkdir %_OUT%\shared
if not exist %_OUT%\glue mkdir %_OUT%\glue
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /LD /Fo%_OUT%\ /Fe%_OUT%\steam_api64.dll fake_steam_api.cpp || exit /b 1
if /i "%~1"=="glue" goto shared
for %%n in (b c d e) do copy /y %_OUT%\steam_api64.dll %_OUT%\fake_%%n.dll >nul || exit /b 1
:shared
cl /nologo /c /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src /Fo%_OUT%\shared\ ..\..\src\s2r_steam.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp || exit /b 1
if /i "%~1"=="glue" goto glue
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src /Fo%_OUT%\ /Fe%_OUT%\steam_test.exe steam_test.cpp %_OUT%\shared\s2r_steam.obj %_OUT%\shared\s2r_net_relay.obj %_OUT%\shared\s2r_net_hub.obj %_OUT%\shared\s2r_net_bridge.obj /link %_OUT%\steam_api64.lib delayimp.lib /DELAYLOAD:steam_api64.dll ws2_32.lib || exit /b 1
if /i "%~1"=="core" exit /b 0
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
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src %PH% /Fo%_OUT%\glue\ /Fe%_OUT%\glue_steam_test.exe glue_steam_test.cpp ..\..\src\s2r_x0.cpp ..\..\src\s2r_steam_x0.cpp ..\..\src\s2r_eos.cpp ..\..\src\s2r_eos_x0.cpp %_OUT%\shared\s2r_steam.obj %_OUT%\shared\s2r_net_relay.obj %_OUT%\shared\s2r_net_hub.obj %_OUT%\shared\s2r_net_bridge.obj /link %_OUT%\steam_api64.lib delayimp.lib /DELAYLOAD:steam_api64.dll ws2_32.lib bcrypt.lib user32.lib %PHL% || exit /b 1
