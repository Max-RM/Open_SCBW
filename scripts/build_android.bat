@echo off
rem Build the Android APK (prepare + native libraries + Gradle assembleRelease).
rem Extra arguments are passed through, e.g.:
rem   build_android.bat --skip-engine
rem   build_android.bat --lint
setlocal
cd /d "%~dp0.."
echo [build_android] %CD%
py scripts\build_nearby.py %*
set "CODE=%ERRORLEVEL%"
if not "%CODE%"=="0" echo [build_android] failed with exit code %CODE%
if not "%CODE%"=="0" pause
exit /b %CODE%
