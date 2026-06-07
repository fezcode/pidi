# Build pidi -> produces build\pidi.exe.
# Links raylib (window/input/GPU) and PDFium (parse/render/text/search/forms/
# annotations). raylib comes from MSYS2 via pkg-config; PDFium is the prebuilt
# bblanchon binary in vendor\pdfium (a MinGW import lib is generated from the DLL,
# see vendor\pdfium\lib\libpdfium.dll.a). pdfium.dll is copied next to the exe.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$gcc = (Get-Command gcc -ErrorAction SilentlyContinue).Source
if (-not $gcc) { throw "gcc not found on PATH (MSYS2 mingw64: pacman -S mingw-w64-x86_64-gcc)" }
$pkg = (Get-Command pkg-config -ErrorAction SilentlyContinue).Source
if (-not $pkg) { throw "pkg-config not found on PATH (pacman -S mingw-w64-x86_64-pkgconf)" }

$pdfiumInc = Join-Path $root 'vendor\pdfium\include'
$pdfiumLib = Join-Path $root 'vendor\pdfium\lib'
$pdfiumDll = Join-Path $root 'vendor\pdfium\bin\pdfium.dll'
if (-not (Test-Path (Join-Path $pdfiumInc 'fpdfview.h'))) { throw 'PDFium headers missing - run tools\fetch-pdfium.ps1' }
if (-not (Test-Path (Join-Path $pdfiumLib 'libpdfium.dll.a'))) { throw 'PDFium MinGW import lib missing - run tools\fetch-pdfium.ps1' }

$cf = (& cmd /c "pkg-config --cflags raylib") -split '\s+' | Where-Object { $_ }
$lf = (& cmd /c "pkg-config --libs raylib")   -split '\s+' | Where-Object { $_ }
if (-not $lf) { throw 'pkg-config could not resolve raylib (pacman -S mingw-w64-x86_64-raylib)' }

$flags = @('-O2','-Wall','-Wextra','-Wno-unused-parameter','-std=c11','-Isrc',"-I$pdfiumInc") + $cf
# -mwindows -> GUI subsystem (no console). CLI modes attach to the parent console.
# winspool = printing; comdlg32 = file/print dialogs; dwmapi = rounded corners.
$winlibs = '-mwindows','-lopengl32','-lgdi32','-lwinmm','-lcomdlg32','-lole32','-loleaut32','-luser32','-ldwmapi','-lshell32','-lwinspool','-lm'

New-Item -ItemType Directory -Force -Path build | Out-Null
$srcFiles = Get-ChildItem src\*.c | Sort-Object Name
$srcs = $srcFiles | ForEach-Object { $_.BaseName }

# Incremental: any .h change invalidates every .o (avoids stale-struct corruption).
$headers = Get-ChildItem src\*.h -ErrorAction SilentlyContinue
$newestHeader = if ($headers) { ($headers | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime } else { [datetime]::MinValue }
$objs = @()
foreach ($s in $srcs) {
    $src = "src\$s.c"; $obj = "build\$s.o"
    $upToDate = (Test-Path $obj) -and
                ((Get-Item $obj).LastWriteTime -gt (Get-Item $src).LastWriteTime) -and
                ((Get-Item $obj).LastWriteTime -gt $newestHeader)
    if ($upToDate) { Write-Output "up-to-date $s"; $objs += $obj; continue }
    Write-Output "compiling $s"
    & $gcc @flags -c $src -o $obj
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $s" }
    $objs += $obj
}

# Embed the Windows .exe icon (optional - needs windres + assets\pidi.ico).
$rcObj = $null
$windres = (Get-Command windres -ErrorAction SilentlyContinue).Source
if ($windres -and (Test-Path 'src\app.rc')) {
    Write-Output 'compiling resource app.rc'
    & $windres 'src\app.rc' -o 'build\app_rc.o'
    if ($LASTEXITCODE -eq 0) { $rcObj = 'build\app_rc.o' }
}

Write-Output 'linking pidi.exe'
$linkObjs = if ($rcObj) { $objs + $rcObj } else { $objs }
& $gcc @linkObjs -o build\pidi.exe "-L$pdfiumLib" -lpdfium @lf @winlibs
if ($LASTEXITCODE -ne 0) { throw 'link failed' }
Copy-Item $pdfiumDll build\ -Force
Write-Output ('built ' + (Resolve-Path build\pidi.exe))
