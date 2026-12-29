@echo off
rem FIFA 09: builds the ReXGlue SDK (third_party\rexglue-sdk) into .\sdk, minimized, low
rem priority. Log: build_sdk.log (last line BUILD_SDK OK / FAILED). Never two SDK builds at the same time.
cd /d "%~dp0"
if not "%1"=="run" (start "fifa09 sdk build" /min /low "%~f0" run & exit /b 0)
echo ===== %date% %time% build_sdk ===== > build_sdk.log
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\build_sdk.ps1" >> build_sdk.log 2>&1
if errorlevel 1 (echo ===== %date% %time% BUILD_SDK FAILED ===== >> build_sdk.log & exit /b 1)
echo ===== %date% %time% BUILD_SDK OK ===== >> build_sdk.log
exit /b 0
