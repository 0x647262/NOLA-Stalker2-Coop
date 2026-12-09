@echo off
call "%~dp0..\_cl_test.cmd" --no-run "%~dp0" out\test_join_api.exe /DS2N_JOIN_TEST /DS2N_SAVE_TEST test_join_api.cpp ..\..\src\s2n_join.cpp ..\..\src\s2n_save.cpp ..\..\src\s2m_wpkg.cpp ..\..\src\s2m_savefile.cpp
