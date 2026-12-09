@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
if not exist out\glue mkdir out\glue
cl /nologo /utf-8 /std:c++latest /EHsc /O2 /W3 /MD /LD /Foout\ /Feout\steam_api64.dll fake_steam_api.cpp || exit /b 1
for %%n in (b c d e) do copy /y out\steam_api64.dll out\fake_%%n.dll >nul || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /O2 /W3 /MD /I..\..\src /Foout\ /Feout\steam_test.exe steam_test.cpp ..\..\src\s2r_steam.cpp ..\..\src\s2r_net.cpp /link out\steam_api64.lib delayimp.lib /DELAYLOAD:steam_api64.dll ws2_32.lib || exit /b 1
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
cl /nologo /utf-8 /std:c++latest /EHsc /O2 /W3 /MD /I..\..\src %PH% /Foout\glue\ /Feout\glue_steam_test.exe glue_steam_test.cpp ..\..\src\s2r_x0.cpp ..\..\src\s2r_steam_x0.cpp ..\..\src\s2r_steam.cpp ..\..\src\s2r_net.cpp /link out\steam_api64.lib delayimp.lib /DELAYLOAD:steam_api64.dll ws2_32.lib %PHL% || exit /b 1
