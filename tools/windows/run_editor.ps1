<#
.SYNOPSIS
  Start the Character Creator editor on Windows.

.DESCRIPTION
  Runs the newest build (or -Preset), from the repository root, with the runtime assets found by the editor's
  resolver (--assets / FB_ASSET_ROOT / ..\CharacterCreatorAssets, see docs\windows\ASSETS.md). Any extra
  arguments are passed to the editor unchanged.

  The editor exports NvOptimusEnablement, so on NVIDIA Optimus laptops it asks for the discrete GPU. The startup log
  line "[gpu] ..." shows which GPU really renders; -RequireGpu NVIDIA makes the editor refuse to start on any other.

.EXAMPLE
  .\tools\windows\run_editor.ps1                              # full body, default head
  .\tools\windows\run_editor.ps1 -Bridge                      # with the automation bridge (AI assistant, tests)
  .\tools\windows\run_editor.ps1 -RequireGpu NVIDIA -- --obj D:\heads\x.obj
#>
param(
    [string]$Preset = "",
    [string]$Assets = "",
    [string]$RequireGpu = "",
    [switch]$Bridge,
    [switch]$HeadOnly,
    [Parameter(ValueFromRemainingArguments = $true)] [string[]]$EditorArgs
)
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path

if ($Preset) {
    $exe = Join-Path $Root "build\$Preset\bin\character-creator.exe"
} else {
    $exe = Get-ChildItem (Join-Path $Root "build\*\bin\character-creator.exe") -ErrorAction SilentlyContinue |
           Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $exe -or -not (Test-Path $exe)) { throw "editor not built: run .\tools\windows\build.ps1" }

$argv = @()
if (-not $HeadOnly) { $argv += "--body" }
if ($Bridge) { $argv += "--bridge" }
if ($Assets) { $argv += @("--assets", $Assets) }
if ($RequireGpu) { $argv += @("--require-gpu", $RequireGpu) }
if ($EditorArgs) { $argv += $EditorArgs }

Set-Location $Root
Write-Host "$exe $($argv -join ' ')" -ForegroundColor DarkGray
& $exe @argv
exit $LASTEXITCODE
