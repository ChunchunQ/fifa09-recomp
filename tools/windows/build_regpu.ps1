# Builds the ReGPU renderer plugin (regpu\ -> rexgpu-regpu.dll) against this project's .\sdk and
# copies it next to fifa09.exe (out\build\win-amd64-release). [euro2008] from mk9-pc's script.
#   powershell -ExecutionPolicy Bypass -File tools\windows\build_regpu.ps1
# Needs: Visual Studio C++ tools with clang (as build_sdk.ps1), Python 3 as `py`, fxc (Windows SDK).
# Run it from a fresh PowerShell window.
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
if (-not (Get-Command py -ErrorAction SilentlyContinue)) { throw "Python 3 ('py') not found: install it from python.org" }
if (-not (Get-Command fxc -ErrorAction SilentlyContinue)) { throw "fxc not found on PATH (Windows SDK)" }

$Build = "$Root\out\build\regpu-main"
$cfg = @("-S", "$Root\regpu", "-B", $Build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
  "-Drexglue_DIR=$Root\sdk\lib\cmake\rexglue", "-DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY=ON")
if (-not (Test-Path "$Build\CMakeCache.txt")) { $cfg += @("-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++") }
Run cmake $cfg
Run cmake @("--build", $Build, "--parallel")
foreach ($dest in "$Root\out\build\win-amd64-release") {
    # [euro2008] DXC beside the exe (ReGPU compiles the translated shaders with it)
    foreach ($d in "dxcompiler.dll", "dxil.dll") { if (Test-Path "$Root\third_party\dxc\bin\x64\$d") { Copy-Item "$Root\third_party\dxc\bin\x64\$d" "$dest\" -Force } }
  if (Test-Path $dest) {
    Copy-Item "$Build\rexgpu-regpu.dll" "$dest\" -Force
    # [mk9] DLSS / FSR 3 module (third_party/ReGPU src/gpu/upscaler_module.cpp), when the SDKs are there
    if (Test-Path "$Build\regpu-upscalers.dll") { Copy-Item "$Build\regpu-upscalers.dll" "$dest\" -Force }
    # [dxcworker] the DXC worker process (shaders compile in it)
    if (Test-Path "$Build\regpu-dxc.exe") { Copy-Item "$Build\regpu-dxc.exe" "$dest\" -Force }
    # [mk9] DLSS 5 neural rendering bridge (regpu/src/nr_dlss5_plugin.cpp)
    if (Test-Path "$Build\regpu-nr.dll") { Copy-Item "$Build\regpu-nr.dll" "$dest\" -Force }
    if (Test-Path "$Build\rexgpu-regpu.pdb") { Copy-Item "$Build\rexgpu-regpu.pdb" "$dest\" -Force }
    $p = "$Root\third_party\dlss\lib\Windows_x86_64\rel\nvngx_dlss.dll"; if (Test-Path $p) { Copy-Item $p "$dest\" -Force }
    foreach ($f in "loader", "upscaler") { $p = "$Root\third_party\FidelityFX\Kits\FidelityFX\signedbin\amd_fidelityfx_${f}_dx12.dll"; if (Test-Path $p) { Copy-Item $p "$dest\" -Force } }
    # [mk9] frame generation runtimes (AMD FSR SDK 2.4 signedbin; NVIDIA Streamline 2.14.16 bin\x64)
    $fg = @("$Root\third_party\FidelityFX\Kits\FidelityFX\signedbin\amd_fidelityfx_framegeneration_dx12.dll") +
          (@("sl.interposer.dll", "sl.common.dll", "sl.dlss_g.dll", "sl.reflex.dll", "sl.pcl.dll", "nvngx_dlssg.dll") |
           ForEach-Object { "$Root\third_party\streamline\bin\x64\$_" })
    foreach ($f in $fg) { if (Test-Path $f) { Copy-Item $f "$dest\" -Force } }
  }
}
Write-Host "OK: rexgpu-regpu.dll built"
