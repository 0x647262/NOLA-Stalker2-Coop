@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_nbot_scene.exe /I..\..\tools\bench\nbot test_nbot_scene.cpp -- ..\..\tools\bench\scenes
