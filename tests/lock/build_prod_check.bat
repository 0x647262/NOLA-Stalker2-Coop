@echo off
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0..\.."
cl /nologo /utf-8 /std:c++latest /EHsc /W3 /Zs /I src src\s2m_lock.cpp
