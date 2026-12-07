@echo off
rem Build Android native libraries for one ABI (default arm64-v8a):
rem   build_native.bat armeabi-v7a
rem Without an ABI argument every ABI is built: arm64-v8a, armeabi-v7a,
rem x86_64, x86. Add --skip-prepare to reuse the prepared engine sources.
setlocal
cd /d "%~dp0.."
echo [build_native] %CD%
if "%~1"=="" (
    py scripts\prepare_native.py
    if errorlevel 1 goto failed
    for %%A in (arm64-v8a armeabi-v7a x86_64 x86) do (
        py scripts\build_native_engine.py %%A --skip-prepare
        if errorlevel 1 goto failed
    )
) else (
    py scripts\build_native_engine.py %*
    if errorlevel 1 goto failed
)
echo [build_native] done
set "CODE=0"
goto finish
:failed
set "CODE=%ERRORLEVEL%"
echo [build_native] failed with exit code %CODE%
:finish
if not "%CODE%"=="0" pause
exit /b %CODE%
