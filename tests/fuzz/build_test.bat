@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
if not exist out\rp mkdir out\rp
if not exist out\sg mkdir out\sg
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
rc /nologo /fo out\s2x_data.res ..\..\src\s2x_data.rc || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DFUZZ_REPLAY /I..\..\src /Foout\rp\ /Feout\fuzz_replay.exe fuzz_net.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ..\x0\stubs.cpp ..\..\src\s2x_flags.cpp ..\..\src\s2x_bridge.cpp ..\..\src\s2x_io.cpp ..\..\src\s2x_sched.cpp out\s2x_data.res ws2_32.lib user32.lib || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /MD /I..\..\src /Foout\sg\ /Feout\seedgen.exe seedgen.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ws2_32.lib || exit /b 1
out\seedgen.exe ..\net\fixtures out\seeds || exit /b 1
out\fuzz_replay.exe --selftest || exit /b 1
out\fuzz_replay.exe out\seeds seeds regress || exit /b 1
exit /b 0
