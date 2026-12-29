@echo off
rem FIFA 09: builds the ReGPU (D3D12) renderer plugin, minimized, low priority. Log: build_regpu.log
rem (last line BUILD_REGPU OK / FAILED).
cd /d "%~dp0"
if not "%1"=="run" (start "fifa09 regpu build" /min /low "%~f0" run & exit /b 0)
echo ===== %date% %time% build_regpu ===== > build_regpu.log
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\build_regpu.ps1" >> build_regpu.log 2>&1
if errorlevel 1 (echo ===== %date% %time% BUILD_REGPU FAILED ===== >> build_regpu.log & exit /b 1)
echo ===== %date% %time% BUILD_REGPU OK ===== >> build_regpu.log
exit /b 0
