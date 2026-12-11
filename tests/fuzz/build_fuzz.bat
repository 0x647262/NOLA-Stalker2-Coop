@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
set "CLANG="
if defined NOLA_LLVM if exist "%NOLA_LLVM%\bin\clang-cl.exe" set "CLANG=%NOLA_LLVM%\bin\clang-cl.exe"
if not defined CLANG for /f "delims=" %%i in ('where clang-cl 2^>nul') do if not defined CLANG set "CLANG=%%i"
if not defined CLANG (echo SKIP no clang-cl (set NOLA_LLVM or put clang-cl on PATH) & exit /b 1)
cd /d "%~dp0"
if not exist out mkdir out
if not exist out\fz mkdir out\fz
rc /nologo /fo out\s2x_data.res ..\..\src\s2x_data.rc || exit /b 1
"%CLANG%" /nologo /utf-8 /std:c++latest /EHsc /Od /Zi /MT /D_DISABLE_STRING_ANNOTATION /D_DISABLE_VECTOR_ANNOTATION /DNOMINMAX /DWIN32_LEAN_AND_MEAN -fsanitize=fuzzer,address -Wno-everything /I..\..\src /Foout\fz\ /Feout\fuzz_net.exe fuzz_net.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ..\x0\stubs.cpp ..\..\src\s2x_flags.cpp ..\..\src\s2x_bridge.cpp ..\..\src\s2x_io.cpp ..\..\src\s2x_sched.cpp out\s2x_data.res ws2_32.lib user32.lib || exit /b 1
"%CLANG%" /nologo /utf-8 /std:c++latest /EHsc /Od /Zi /MT /D_DISABLE_STRING_ANNOTATION /D_DISABLE_VECTOR_ANNOTATION /DNOMINMAX /DWIN32_LEAN_AND_MEAN -fsanitize=fuzzer,address -Wno-everything /I..\..\src /Foout\fz\ /Feout\fuzz_sav.exe fuzz_sav.cpp ..\..\src\s2m_savefile.cpp ..\..\src\s2m_strip.cpp ..\..\src\s2m_wsplice.cpp || exit /b 1
"%CLANG%" /nologo /utf-8 /std:c++latest /EHsc /Od /Zi /MT /D_DISABLE_STRING_ANNOTATION /D_DISABLE_VECTOR_ANNOTATION /DNOMINMAX /DWIN32_LEAN_AND_MEAN -fsanitize=fuzzer,address -Wno-everything /I..\..\src /Foout\fz\ /Feout\fuzz_overlay.exe fuzz_overlay.cpp || exit /b 1
"%CLANG%" /nologo /utf-8 /std:c++latest /EHsc /Od /Zi /MT /D_DISABLE_STRING_ANNOTATION /D_DISABLE_VECTOR_ANNOTATION /DNOMINMAX /DWIN32_LEAN_AND_MEAN -fsanitize=fuzzer,address -Wno-everything /I..\..\src /Foout\fz\ /Feout\fuzz_vault_tlv.exe fuzz_vault_tlv.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp || exit /b 1
"%CLANG%" /nologo /utf-8 /std:c++latest /EHsc /Od /Zi /MT /D_DISABLE_STRING_ANNOTATION /D_DISABLE_VECTOR_ANNOTATION /DNOMINMAX /DWIN32_LEAN_AND_MEAN -fsanitize=fuzzer,address -Wno-everything /I..\..\src /Foout\fz\ /Feout\fuzz_npcb.exe fuzz_npcb.cpp ..\..\src\s2r_bin.cpp || exit /b 1
if defined NOLA_LLVM copy /y "%NOLA_LLVM%\lib\clang\23\lib\windows\clang_rt.asan_dynamic-x86_64.dll" out\ >nul 2>nul
exit /b 0
