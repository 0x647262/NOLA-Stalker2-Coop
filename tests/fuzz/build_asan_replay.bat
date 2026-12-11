@echo off
rem ASan replay build for the standalone offline fuzz targets. NolaNative.dll is never built with ASan.
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
for %%d in (out\asan out\asan\net out\asan\sg out\asan\sav out\asan\overlay out\asan\vault_tlv out\asan\npcb out\asan\seeds) do if not exist %%d mkdir %%d
set "_CF=/nologo /utf-8 /std:c++latest /EHsc /MD /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DFUZZ_REPLAY /I..\..\src /fsanitize=address /Zi /O1"

rem The ASan runtime ships beside cl.exe in the MSVC toolset; it must sit next to every instrumented exe.
for /f "delims=" %%P in ('where cl') do if not defined _CLDIR set "_CLDIR=%%~dpP"
if not exist "%_CLDIR%clang_rt.asan_dynamic-x86_64.dll" echo ASan runtime DLL not found in %_CLDIR%>&2
if not exist "%_CLDIR%clang_rt.asan_dynamic-x86_64.dll" exit /b 1
copy /y "%_CLDIR%clang_rt.asan_dynamic-x86_64.dll" out\asan\ >nul || exit /b 1

rc /nologo /fo out\asan\s2x_data.res ..\..\src\s2x_data.rc || exit /b 1
cl %_CF% /Fd:out\asan\fuzz_net.pdb /Foout\asan\net\ /Feout\asan\fuzz_net.exe fuzz_net.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ..\x0\stubs.cpp ..\..\src\s2x_flags.cpp ..\..\src\s2x_bridge.cpp ..\..\src\s2x_io.cpp ..\..\src\s2x_sched.cpp out\asan\s2x_data.res ws2_32.lib user32.lib || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc /MD /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I..\..\src /Foout\asan\sg\ /Feout\asan\seedgen.exe seedgen.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ws2_32.lib || exit /b 1
out\asan\seedgen.exe ..\net\fixtures out\asan\seeds || exit /b 1
out\asan\fuzz_net.exe --selftest || exit /b 1
out\asan\fuzz_net.exe out\asan\seeds seeds regress || exit /b 1

cl %_CF% /Fd:out\asan\fuzz_sav.pdb /Foout\asan\sav\ /Feout\asan\fuzz_sav.exe fuzz_sav.cpp ..\..\src\s2m_savefile.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_wsplice.cpp || exit /b 1
out\asan\fuzz_sav.exe --selftest || exit /b 1
out\asan\fuzz_sav.exe seeds_sav || exit /b 1

cl %_CF% /Fd:out\asan\fuzz_overlay.pdb /Foout\asan\overlay\ /Feout\asan\fuzz_overlay.exe fuzz_overlay.cpp || exit /b 1
out\asan\fuzz_overlay.exe --selftest || exit /b 1
out\asan\fuzz_overlay.exe seeds_overlay || exit /b 1

cl %_CF% /Fd:out\asan\fuzz_vault_tlv.pdb /Foout\asan\vault_tlv\ /Feout\asan\fuzz_vault_tlv.exe fuzz_vault_tlv.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
out\asan\fuzz_vault_tlv.exe --selftest || exit /b 1
out\asan\fuzz_vault_tlv.exe seeds_vault || exit /b 1

cl %_CF% /Fd:out\asan\fuzz_npcb.pdb /Foout\asan\npcb\ /Feout\asan\fuzz_npcb.exe fuzz_npcb.cpp ..\..\src\s2r_bin.cpp || exit /b 1
out\asan\fuzz_npcb.exe --selftest || exit /b 1
out\asan\fuzz_npcb.exe seeds_npcb || exit /b 1

exit /b 0
