param(
    [ValidatePattern('^[0-9A-Za-z][0-9A-Za-z._-]*$')]
    [string]$Version = '1.0.2',
    [string]$OutputDir = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $OutputDir) { $OutputDir = Join-Path $root 'release' }
$name = "Packed-v$Version-win64"
$stage = Join-Path $root "build\release-stage\$name"
$zip = Join-Path $OutputDir "$name.zip"
$sha = "$zip.sha256"

foreach ($file in @('Packed.exe', 'PackedSFX-template.exe')) {
    $source = Join-Path $root "dist\$file"
    if (-not (Test-Path -LiteralPath $source)) { throw "Missing $source. Run tools\build.ps1 -Target all first." }
}
New-Item -ItemType Directory -Force -Path $OutputDir, $stage | Out-Null

Copy-Item -LiteralPath (Join-Path $root 'dist\Packed.exe') -Destination (Join-Path $stage 'Packed.exe') -Force
Copy-Item -LiteralPath (Join-Path $root 'dist\PackedSFX-template.exe') -Destination (Join-Path $stage 'PackedSFX-template.exe') -Force
Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $stage 'LICENSE.txt') -Force
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination (Join-Path $stage 'THIRD_PARTY_NOTICES.md') -Force
$guide = Get-ChildItem -LiteralPath (Join-Path $root 'docs') -Filter '*.md' |
    Where-Object { $_.Name -ne 'BUILDING.md' } | Select-Object -First 1
if (-not $guide) { throw 'User guide not found in docs.' }
Copy-Item -LiteralPath $guide.FullName -Destination (Join-Path $stage $guide.Name) -Force
Copy-Item -LiteralPath (Join-Path $root 'third_party\7zip\License.txt') -Destination (Join-Path $stage '7-Zip-License.txt') -Force

if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal -Force
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath $sha -Value "$hash  $name.zip" -Encoding Ascii
Write-Host ("[release] {0} ({1:N0} bytes)" -f $zip, (Get-Item -LiteralPath $zip).Length)
Write-Host "[release] sha256 $hash"
