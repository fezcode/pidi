# Fetch the prebuilt PDFium (BSD) win-x64 binary and generate a MinGW import lib.
# PDFium is impractical to build from source (depot_tools/gn/ninja/Chromium), so we
# link the maintained bblanchon/pdfium-binaries release. The DLL ships with an MSVC
# import lib (.dll.lib); we additionally generate a GNU import lib (.dll.a) for the
# mingw gcc toolchain via gendef + dlltool.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$v = Join-Path $root 'vendor\pdfium'
New-Item -ItemType Directory -Force -Path $v | Out-Null

$url = 'https://github.com/bblanchon/pdfium-binaries/releases/latest/download/pdfium-win-x64.tgz'
$tgz = Join-Path $v 'pdfium-win-x64.tgz'
Write-Output "downloading $url"
curl.exe -L --fail -o $tgz $url
if ($LASTEXITCODE -ne 0) { throw 'download failed' }
Write-Output 'extracting'
tar -xzf $tgz -C $v

Set-Location (Join-Path $v 'bin')
Write-Output 'generating MinGW import lib (libpdfium.dll.a)'
gendef pdfium.dll | Out-Null
dlltool -d pdfium.def -D pdfium.dll -l (Join-Path $v 'lib\libpdfium.dll.a')
if (-not (Test-Path (Join-Path $v 'lib\libpdfium.dll.a'))) { throw 'import lib generation failed' }

$ver = Get-Content (Join-Path $v 'VERSION') | Out-String
Write-Output "PDFium ready:`n$ver"
