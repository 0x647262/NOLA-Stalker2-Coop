@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
if not exist out\fm mkdir out\fm
if not exist out\msvc mkdir out\msvc
if not exist out\fm_sav mkdir out\fm_sav
if not exist out\fm_overlay mkdir out\fm_overlay
if not exist out\fm_vault_tlv mkdir out\fm_vault_tlv
if not exist out\fm_npcb mkdir out\fm_npcb
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/O2"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
rc /nologo /fo out\s2x_data.res ..\..\src\s2x_data.rc || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /Zi /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /fsanitize=address /fsanitize=fuzzer /I..\..\src /Foout\fm\ /Feout\msvc\fuzz_net.exe fuzz_net.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ..\x0\stubs.cpp ..\..\src\s2x_flags.cpp ..\..\src\s2x_bridge.cpp ..\..\src\s2x_io.cpp ..\..\src\s2x_sched.cpp out\s2x_data.res ws2_32.lib user32.lib || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /Zi /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /fsanitize=address /fsanitize=fuzzer /I..\..\src /Foout\fm_sav\ /Feout\msvc\fuzz_sav.exe fuzz_sav.cpp ..\..\src\s2m_savefile.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_wsplice.cpp || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /Zi /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /fsanitize=address /fsanitize=fuzzer /I..\..\src /Foout\fm_overlay\ /Feout\msvc\fuzz_overlay.exe fuzz_overlay.cpp || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /Zi /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /fsanitize=address /fsanitize=fuzzer /I..\..\src /Foout\fm_vault_tlv\ /Feout\msvc\fuzz_vault_tlv.exe fuzz_vault_tlv.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /Zi /MD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /fsanitize=address /fsanitize=fuzzer /I..\..\src /Foout\fm_npcb\ /Feout\msvc\fuzz_npcb.exe fuzz_npcb.cpp ..\..\src\s2r_bin.cpp || exit /b 1
for /f "delims=" %%p in ('where clang_rt.asan_dynamic-x86_64.dll') do copy /y "%%p" out\msvc\ >nul
exit /b 0
