@echo off
call "%~dp0..\_cl_test.cmd" "%~dp0" out\test_sxreq.exe /MD test_sxreq.cpp ..\..\src\s2r_bin.cpp ..\..\src\s2r_net_relay.cpp ..\..\src\s2r_net_hub.cpp ..\..\src\s2r_net_bridge.cpp ws2_32.lib
