@echo off
set PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0..\.."
cl /nologo /utf-8 /std:c++20 /EHsc /W3 /Zs /I src src\s2m_lock.cpp
