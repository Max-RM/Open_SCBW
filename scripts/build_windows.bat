@echo off
rem Build the Windows frontend (OpenSCBW.exe + StarDroidTest.exe).
rem Extra arguments are passed through, e.g.:
rem   build_windows.bat --arch x86
rem   build_windows.bat --skip-prepare
setlocal
cd /d "%~dp0.."
echo [build_windows] %CD%
py scripts\build_windows.py %*
set "CODE=%ERRORLEVEL%"
if not "%CODE%"=="0" echo [build_windows] failed with exit code %CODE%
if not "%CODE%"=="0" pause
exit /b %CODE%
