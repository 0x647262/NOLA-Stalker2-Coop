@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
if not exist out\fm mkdir out\fm
if not exist out\msvc mkdir out\msvc
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
rc /nologo /fo out\s2x_data.res ..\..\src\s2x_data.rc || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /Zi /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /fsanitize=address /fsanitize=fuzzer /I..\..\src /Foout\fm\ /Feout\msvc\fuzz_net.exe fuzz_net.cpp ..\x0\stubs.cpp ..\..\src\s2x_flags.cpp ..\..\src\s2x_bridge.cpp ..\..\src\s2x_io.cpp ..\..\src\s2x_sched.cpp out\s2x_data.res ws2_32.lib user32.lib || exit /b 1
for /f "delims=" %%p in ('where clang_rt.asan_dynamic-x86_64.dll') do copy /y "%%p" out\msvc\ >nul
exit /b 0
