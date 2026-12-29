# Builds the ReXGlue SDK (third_party\rexglue-sdk, see BUILDING.md) and installs it into .\sdk.
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path "$PSScriptRoot\..\..").Path
$Sdk = "$Root\third_party\rexglue-sdk"
$Build = "$Root\out\sdk-build"
$WinSdk = "10.0.26100.0"
if (-not (Test-Path "$Sdk\CMakeLists.txt")) { throw "SDK source not found: $Sdk" }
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
Write-Host "SDK source: $Sdk"
Write-Host "SDK build:  $Build"
if (-not (Test-Path "$Build\build.ninja")) {
  Run cmake @("-S", $Sdk, "-B", $Build, "-G", "Ninja Multi-Config", "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
    "-DCMAKE_C_FLAGS=-march=x86-64-v2", "-DCMAKE_CXX_FLAGS=-march=x86-64-v2", "-DCMAKE_CXX_STANDARD=23",
    "-DCMAKE_CONFIGURATION_TYPES=Debug;Release;RelWithDebInfo", "-DREXGLUE_USE_VULKAN=ON", "-DREXGLUE_ENABLE_FIDELITYFX=OFF",
    "-DREXGLUE_BUILD_TESTS=OFF")
}
Run cmake @("--build", $Build, "--config", "Release", "--parallel")
Run cmake @("--install", $Build, "--config", "Release", "--prefix", "$Root\sdk")
Write-Host "OK: SDK built and installed into $Root\sdk"
