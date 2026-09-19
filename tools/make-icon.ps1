# Regenerate all icon assets and the runtime renderer from the shared design.
$ErrorActionPreference = 'Stop'
python (Join-Path $PSScriptRoot 'make-icon.py')
if ($LASTEXITCODE -ne 0) { throw 'Icon generation failed (requires Python, Pillow and gcc).' }
