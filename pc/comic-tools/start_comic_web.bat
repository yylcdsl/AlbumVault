@echo off
setlocal EnableExtensions
title Comic Download Server
cd /d "%~dp0"

rem Use PYTHON if set; otherwise look up python on PATH.
set "PY="
if defined PYTHON set "PY=%PYTHON%"
if not defined PY for /f "usebackq delims=" %%P in (`where python 2^>nul`) do if not defined PY set "PY=%%P"
if not defined PY (
    echo [ERROR] Python not found. Install Python 3 with requests and beautifulsoup4,
    echo         or set the PYTHON environment variable to python.exe.
    pause
    exit /b 1
)

echo Starting local comic download server ...
"%PY%" comic_web.py --port 8765
echo.
echo Service stopped.
exit /b 0
