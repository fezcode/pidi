# make-icon.ps1 - generate assets\pidi.ico (the gold "document" app mark) at
# several sizes, packed as PNG-in-ICO entries. Run once; commit the .ico.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$assets = Join-Path $root 'assets'
New-Item -ItemType Directory -Force -Path $assets | Out-Null

function New-RoundRect([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

function Draw-Icon([int]$S) {
    $bmp = New-Object System.Drawing.Bitmap($S, $S)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)
    $gold = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(201, 164, 90))
    $dark = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(8, 7, 5))
    $g.FillPath($gold, (New-RoundRect ($S*0.11) ($S*0.07) ($S*0.78) ($S*0.86) ($S*0.16)))
    $g.FillPath($dark, (New-RoundRect ($S*0.29) ($S*0.27) ($S*0.42) ($S*0.086) ($S*0.043)))
    $g.FillPath($dark, (New-RoundRect ($S*0.29) ($S*0.45) ($S*0.42) ($S*0.078) ($S*0.039)))
    $g.FillPath($dark, (New-RoundRect ($S*0.29) ($S*0.63) ($S*0.27) ($S*0.078) ($S*0.039)))
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return $ms.ToArray()
}

$sizes = @(16, 32, 48, 64, 128, 256)
$pngs = New-Object System.Collections.ArrayList
foreach ($s in $sizes) { [void]$pngs.Add((Draw-Icon $s)) }
Write-Output ("png byte sizes: " + (($pngs | ForEach-Object { $_.Length }) -join ', '))

$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($out)
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$sizes.Count)   # ICONDIR
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $len = $pngs[$i].Length
    $dim = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$dim); $bw.Write([byte]$dim)              # width, height
    $bw.Write([byte]0); $bw.Write([byte]0)                     # colors, reserved
    $bw.Write([uint16]1); $bw.Write([uint16]32)               # planes, bitcount
    $bw.Write([uint32]$len); $bw.Write([uint32]$offset)        # bytesInRes, offset
    $offset += $len
}
for ($i = 0; $i -lt $sizes.Count; $i++) { $bw.Write([byte[]]$pngs[$i], 0, $pngs[$i].Length) }
$bw.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $assets 'pidi.ico'), $out.ToArray())
Write-Output ("wrote {0} ({1} sizes)" -f (Join-Path $assets 'pidi.ico'), $sizes.Count)
