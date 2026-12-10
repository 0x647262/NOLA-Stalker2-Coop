@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W4 /MD /LD /I..\..\src /Foout\ /Feout\EOSSDK-Win64-Shipping.dll fake_eos_sdk.cpp || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W4 /MD /I..\..\src /Foout\ /Feout\check_abi.exe check_abi.cpp || exit /b 1
out\check_abi.exe || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W4 /MD /I..\..\src /Foout\ /Feout\eos_test.exe eos_test.cpp ..\..\src\s2r_eos.cpp /link ws2_32.lib bcrypt.lib || exit /b 1
out\eos_test.exe || exit /b 1
cl /nologo /utf-8 /std:c++latest /EHsc %_MP% %_OPT% /W4 /MD /I..\..\src /Foout\ /Feout\smoke_real_dll.exe smoke_real_dll.cpp || exit /b 1
out\smoke_real_dll.exe || exit /b 1
