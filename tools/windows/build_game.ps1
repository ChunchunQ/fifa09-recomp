# Builds fifa09.exe (Release) against this project's .\sdk (from build_sdk.bat). Run codegen first.
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path "$PSScriptRoot\..\..").Path
$WinSdk = "10.0.26100.0"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "Visual Studio C++ tools not found" }
Import-Module "$vsPath\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64 -winsdk=$WinSdk" | Out-Null
foreach ($v in "INCLUDE", "LIB", "LIBPATH") {
  $parts = ([Environment]::GetEnvironmentVariable($v) -split ';') | Where-Object { $_ -and ($_ -notmatch 'Windows Kits\\10\\(include|lib)\\10\.' -or $_ -match [regex]::Escape($WinSdk)) }
  [Environment]::SetEnvironmentVariable($v, ($parts -join ';'))
}
function Run($exe, [string[]]$argv) {
  & $exe @argv
  if ($LASTEXITCODE -ne 0) { throw "$exe failed with exit code $LASTEXITCODE" }
}
Get-Process fifa09 -ErrorAction SilentlyContinue | Stop-Process -Force
$Build = "$Root\out\build\win-amd64-release"
# Always explicit: never let CMake's package registry pick another game's SDK (FIFA lesson, MK9 build_sdk.ps1).
$cfg = @("-S", $Root, "-B", $Build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
  "-Drexglue_DIR=$Root\sdk\lib\cmake\rexglue", "-DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY=ON")
if (-not (Test-Path "$Build\CMakeCache.txt")) { $cfg += @("-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++") }
Run cmake $cfg
Run cmake @("--build", $Build, "--parallel")
foreach ($dll in "rexruntime.dll", "rexgpu-xenos.dll") {
  if (Test-Path "$Root\sdk\bin\$dll") { Copy-Item "$Root\sdk\bin\$dll" "$Build\" -Force }
}
Write-Host "OK: fifa09.exe built in $Build"
