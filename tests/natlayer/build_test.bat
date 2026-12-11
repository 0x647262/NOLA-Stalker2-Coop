@echo off
setlocal
call "%~dp0..\_vsenv.cmd" || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
set "_OPT=%NOLA_TEST_OPT%"
if not defined _OPT set "_OPT=/Od"
set "_MP=%NOLA_CL_MP%"
if not defined _MP set "_MP=/MP"
uv run --no-project python -I mkrsp.py || exit /b 1
rem compile the split NAT translation units on their own first: the unity test below
rem cannot catch a missing shared declaration because everything lands in one TU
for %%f in (s2n_nat_hooks s2n_nat_look s2n_nat_host s2n_nat_client) do (
    cl /c @out\cl.rsp %_OPT% /Foout\%%f.tu.obj ..\..\src\%%f.cpp || exit /b 1
)
cl /c @out\cl.rsp %_MP% %_OPT% /Foout\ test_natlayer.cpp || exit /b 1
link /nologo /OUT:out\test_natlayer.exe out\test_natlayer.obj @out\link.rsp /FORCE:UNRESOLVED /IGNORE:4088 /MAP:out\test_natlayer.map || exit /b 1
dumpbin /imports out\test_natlayer.exe > out\imports.txt
uv run --no-project python -I mkstub.py || exit /b 1
cl /nologo /utf-8 /LD /Foout\ui_stub.obj out\ue4ss_stub.c /Fe:out\UE4SS.dll /link /DEF:out\ue4ss_stub.def /NOENTRY /IGNORE:4070 || exit /b 1
out\test_natlayer.exe
exit /b %errorlevel%
