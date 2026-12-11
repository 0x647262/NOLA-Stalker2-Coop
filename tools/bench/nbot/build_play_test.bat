@echo off
uv run --no-project python -I "%~dp0..\..\..\tests\test_build.py" --run nbot_play %*
