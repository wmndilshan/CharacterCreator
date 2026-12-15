<#
.SYNOPSIS
  Configure and build the editor, tools and native tests with a CMake preset (MinGW-w64 GCC + Ninja).

.EXAMPLE
  .\tools\windows\build.ps1                      # windows-mingw-release, all targets
  .\tools\windows\build.ps1 -Preset windows-mingw-debug
  .\tools\windows\build.ps1 -Target platform_test -Test
#>
param(
    [string]$Preset = "windows-mingw-release",
    [string]$Target = "",
    [switch]$Test,
    [int]$Jobs = 0
)
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Set-Location $Root

foreach ($tool in "cmake", "ninja", "g++") {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool not found on PATH (see docs\windows\BUILD.md)" }
}

# main.cpp needs ~2.5 GB of RAM to compile: limit parallel jobs on small machines.
if ($Jobs -le 0) {
    $gb = [math]::Floor((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)
    $Jobs = if ($gb -ge 12) { [Environment]::ProcessorCount } else { 2 }
}

cmake --preset $Preset
if ($LASTEXITCODE -ne 0) { throw "configure failed" }
$buildArgs = @("--build", "--preset", $Preset, "--parallel", $Jobs)
if ($Target) { $buildArgs += @("--target", $Target) }
cmake @buildArgs
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "Built: build\$Preset\bin\character-creator.exe" -ForegroundColor Green

if ($Test) {
    ctest --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "tests failed" }
}
