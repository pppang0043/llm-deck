@echo off
chcp 65001 >nul
setlocal
rem Updates this helper folder to the newest GitHub release (keeps app\config.toml) and reinstalls. See INSTALL.txt 6.
rem "update.cmd --zip <file>" uses a zip downloaded on another PC instead of GitHub.
set "PYTHONIOENCODING=utf-8"
set "PY="
rem 1) The Python chosen by the last install, 2) the Python launcher, 3) python on PATH
if exist "%~dp0app\python.txt" set /p PY=<"%~dp0app\python.txt"
if defined PY if exist "%PY%" goto found
set "PY="
for /f "delims=" %%P in ('py -3 -c "import sys; print(sys.executable)" 2^>nul') do set "PY=%%P"
if defined PY if exist "%PY%" goto found
set "PY="
for /f "delims=" %%P in ('python -c "import sys; print(sys.executable)" 2^>nul') do set "PY=%%P"
if defined PY if exist "%PY%" goto found
echo Python 을 찾지 못했습니다. install.cmd 로 먼저 설치하세요.
pause
exit /b 1

:found
rem update.py overwrites this file while it runs, so cmd must not read past this line: keep it one line.
"%PY%" "%~dp0app\windows\update.py" %* & pause & exit /b
