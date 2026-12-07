@echo off
rem Regenerate OpenSCBW_Core\native-engine from the pinned source + patch stack
rem and refresh OpenSCBW_Core\native\generated.
setlocal
cd /d "%~dp0.."
echo [prepare_native] %CD%
py scripts\prepare_native.py %*
set "CODE=%ERRORLEVEL%"
if not "%CODE%"=="0" echo [prepare_native] failed with exit code %CODE%
if not "%CODE%"=="0" pause
exit /b %CODE%
