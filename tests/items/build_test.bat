@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /Fe:test_items.exe test_items.cpp ..\..\src\s2m_items_inv.cpp ..\..\src\s2m_items_art.cpp ..\..\src\s2m_items_loot.cpp ..\..\src\s2m_items_drop.cpp ..\..\src\s2m_items_qg.cpp ..\..\src\s2x_istate.cpp || exit /b 1
"%CD%\test_items.exe" || exit /b 1
cl /nologo /c /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W3 /Fo:x0_check.obj ..\..\src\s2m_items_x0.cpp || exit /b 1
rem The detector `.cfg` overlay parser lives in tests/mod_overlay (pure header logic) and is
rem exercised from here so the `items` suite runs it alongside the detector radius tests.
call "%~dp0..\mod_overlay\build_test.bat" || exit /b 1
del *.obj
