@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_det_cfg.exe /wd4100 test_det_cfg.cpp
