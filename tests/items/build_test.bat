@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /W3 /Fe:test_items.exe test_items.cpp ..\..\src\s2m_items.cpp ..\..\src\s2x_istate.cpp || exit /b 1
"%CD%\test_items.exe" || exit /b 1
cl /nologo /c /std:c++20 /EHsc /W3 /Fo:x0_check.obj ..\..\src\s2m_items_x0.cpp || exit /b 1
del *.obj
