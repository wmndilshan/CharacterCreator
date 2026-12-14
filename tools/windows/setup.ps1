<#
.SYNOPSIS
  One-time developer setup on Windows: Python venv + pipeline packages, agent packages, asset verification.

.DESCRIPTION
  - Creates .venv with the given Python 3.12 interpreter and installs requirements/windows-pipeline.txt
    (CPU-only PyTorch: the photo pipeline's segmentation runs fine on the CPU, and the editor's OpenGL rendering
    does not depend on it).
  - Installs the AI agent's npm packages from its lockfile (npm ci) and compiles it.
  - Verifies the runtime assets against ..\CharacterCreatorAssets\MANIFEST.sha256 (presence only with -Quick).

.EXAMPLE
  .\tools\windows\setup.ps1 -Python "C:\Users\User\AppData\Local\Programs\Python\Python312\python.exe"
#>
param(
    [string]$Python = "py -3.12",
    [switch]$SkipPipeline,
    [switch]$SkipAgent,
    [switch]$Quick
)
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Set-Location $Root
$VenvPy = Join-Path $Root ".venv\Scripts\python.exe"

function Invoke-Checked([string]$What, [scriptblock]$Block) {
    Write-Host "== $What" -ForegroundColor Cyan
    & $Block
    if ($LASTEXITCODE -ne 0) { throw "$What failed (exit $LASTEXITCODE)" }
}

if (-not (Test-Path $VenvPy)) {
    Invoke-Checked "create .venv" {
        if ($Python -like "py *") { & py ($Python.Split(" ")[1]) -m venv .venv } else { & $Python -m venv .venv }
    }
}
Invoke-Checked "upgrade pip" { & $VenvPy -m pip install --upgrade pip --quiet }
if (-not $SkipPipeline) {
    Invoke-Checked "pipeline packages" { & $VenvPy -m pip install -r requirements\windows-pipeline.txt }
}
Invoke-Checked "test packages" { & $VenvPy -m pip install -r requirements\testing.txt --quiet }

if (-not $SkipAgent) {
    $node = Get-Command node -ErrorAction SilentlyContinue
    if (-not $node) { Write-Warning "Node.js 20+ not found: the AI assistant will be unavailable" }
    else {
        Push-Location agent
        try {
            Invoke-Checked "agent: npm ci" { npm ci --no-audit --no-fund }
            Invoke-Checked "agent: build" { npm run build }
        } finally { Pop-Location }
    }
}

$verifyArgs = @("tools\cc_assets.py", "verify")
if ($Quick) { $verifyArgs += "--quick" }
& $VenvPy @verifyArgs
if ($LASTEXITCODE -ne 0) { Write-Warning "runtime assets are incomplete: see docs\windows\ASSETS.md" }
Write-Host "Setup complete. Next: .\tools\windows\build.ps1" -ForegroundColor Green
