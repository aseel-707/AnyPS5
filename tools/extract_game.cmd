@echo off
setlocal DisableDelayedExpansion
if "%~1"=="" (
    echo Drop a ZIP or raw exFAT file onto this script.
    exit /b 2
)
python -X utf8 "%~dp0extract_game.py" "%~f1"
exit /b %errorlevel%
