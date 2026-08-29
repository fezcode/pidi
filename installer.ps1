# installer.ps1 - build a Windows Setup.exe with Forge.
# Runs build.ps1 + bundle.ps1 (staging pidi.exe + pdfium.dll + DLLs into
# dist\win-x64), then runs Forge (expected at ..\Forge) against forge.toml to
# emit dist\installer\pidi-Setup-<version>.exe. Pass -SkipBuild to reuse an
# existing dist\win-x64.
param(
  [string]$ForgeDir = "..\Forge",
  [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$forgeRoot   = Resolve-Path $ForgeDir
$forgeGui    = Join-Path $forgeRoot "build\forge.exe"
$uninstaller = Join-Path $forgeRoot "build\uninstall.exe"
$stageDir    = Join-Path $PSScriptRoot "dist\win-x64"
$outDir      = Join-Path $PSScriptRoot "dist\installer"

if (-not $SkipBuild) {
    Write-Host "[1/4] Building + bundling pidi..." -ForegroundColor Cyan
    & (Join-Path $PSScriptRoot "build.ps1")
    if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed (exit $LASTEXITCODE)" }
    & (Join-Path $PSScriptRoot "bundle.ps1")
} else {
    Write-Host "[1/4] Skipping rebuild (-SkipBuild)" -ForegroundColor DarkGray
}
if (-not (Test-Path (Join-Path $stageDir "pidi.exe"))) { throw "Missing dist\win-x64\pidi.exe - run without -SkipBuild." }

Write-Host "`n[2/4] Payload staged in $stageDir" -ForegroundColor Cyan
Write-Host ("  {0} files" -f (Get-ChildItem $stageDir).Count) -ForegroundColor DarkGray

Write-Host "`n[3/4] Checking for forge.exe..." -ForegroundColor Cyan
if (-not (Test-Path $forgeGui)) { throw "Missing $forgeGui. Run 'gobake build' in $forgeRoot first." }
if (-not (Test-Path $uninstaller)) { throw "Missing $uninstaller. Run 'gobake build' in $forgeRoot first." }

Write-Host "`n[4/4] Building Setup.exe..." -ForegroundColor Cyan
function Invoke-Forge {
    param([string[]]$ForgeArgs)
    $p = Start-Process -FilePath $forgeGui -ArgumentList $ForgeArgs -Wait -PassThru -NoNewWindow
    if ($p.ExitCode -ne 0) { throw "forge $($ForgeArgs -join ' ') failed (exit $($p.ExitCode))" }
}
Invoke-Forge @("validate", "forge.toml")
Invoke-Forge @("build", "--out", $outDir)

$setup = Get-ChildItem $outDir -Filter "pidi-Setup-*.exe" | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $setup) { throw "Setup.exe not found in $outDir after build." }

# Verify PE subsystem is GUI (2) - guards against a console-window regression.
$bytes    = [System.IO.File]::ReadAllBytes($setup.FullName)
$peOffset = [BitConverter]::ToInt32($bytes, 0x3C)
$subsys   = [BitConverter]::ToUInt16($bytes, $peOffset + 24 + 68)
$subName  = switch ($subsys) { 2 { "GUI" } 3 { "CONSOLE" } default { "OTHER($subsys)" } }

Write-Host ""
Write-Host "Done. Output: $($setup.FullName)" -ForegroundColor Green
Write-Host ("  size:      {0} MB" -f [math]::Round($setup.Length/1MB,1))
Write-Host ("  subsystem: {0}" -f $subName)
if ($subsys -ne 2) {
    Write-Warning "Subsystem is not GUI - a console window will appear when users run Setup.exe."
}
