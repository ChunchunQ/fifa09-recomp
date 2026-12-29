@echo off
rem FIFA 09: ReXGlue codegen of assets\default.xex with .\sdk\bin\rexglue.exe (from build_sdk.bat).
rem Log: codegen.log (last line CODEGEN OK / FAILED).
cd /d "%~dp0"
if not "%1"=="run" (start "fifa09 codegen" /min /low "%~f0" run & exit /b 0)
echo ===== %date% %time% codegen ===== > codegen.log
if not exist "sdk\bin\rexglue.exe" (echo sdk\bin\rexglue.exe missing: run build_sdk.bat first >> codegen.log & goto fail)
"sdk\bin\rexglue.exe" codegen fifa09_manifest.toml >> codegen.log 2>&1
if errorlevel 1 goto fail
rem vpkd3d128 FLOAT16 sign fix (14 Dec, see tools\windows\fix_vpkd3d.ps1)
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\fix_vpkd3d.ps1" >> codegen.log 2>&1
if errorlevel 1 goto fail
echo ===== %date% %time% CODEGEN OK ===== >> codegen.log
exit /b 0
:fail
echo ===== %date% %time% CODEGEN FAILED ===== >> codegen.log
exit /b 1
