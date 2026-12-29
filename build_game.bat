@echo off
rem FIFA 09: builds fifa09.exe (minimized, low priority). Log: build_game.log (last line BUILD_GAME OK / FAILED).
cd /d "%~dp0"
if not "%1"=="run" (start "fifa09 game build" /min /low "%~f0" run & exit /b 0)
echo ===== %date% %time% build_game ===== > build_game.log
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\build_game.ps1" >> build_game.log 2>&1
if errorlevel 1 (echo ===== %date% %time% BUILD_GAME FAILED ===== >> build_game.log & exit /b 1)
echo ===== %date% %time% BUILD_GAME OK ===== >> build_game.log
exit /b 0
