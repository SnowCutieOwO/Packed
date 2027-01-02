param(
    [ValidateSet('all', 'sfx', 'builder')]
    [string]$Target = 'all'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build'
$obj = Join-Path $build 'obj'
$bin = Join-Path $build 'bin'
$res = Join-Path $build 'res'
New-Item -ItemType Directory -Force -Path $obj, $bin, $res, (Join-Path $root 'dist') | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; install Visual Studio Build Tools.' }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'MSVC x64 build tools not found.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

# Size-oriented whole-program optimization. /GL objects are linked with LTCG
# and identical COMDAT folding; /Gy+/Gw allow dead code and data elimination.
$flags = '/nologo /MP /std:c++17 /utf-8 /EHsc /O1 /GL /Gy /Gw /Zc:inline /MT /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS'
$linkFlags = '/SUBSYSTEM:WINDOWS /MACHINE:X64 /LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO'
$toolFlags = '/nologo /std:c++17 /utf-8 /EHsc /O2 /MT /W3 /DNOMINMAX /DUNICODE /D_UNICODE'
$libs = 'user32.lib gdi32.lib advapi32.lib comctl32.lib uxtheme.lib gdiplus.lib winmm.lib shell32.lib ole32.lib uuid.lib shlwapi.lib'

$bat = New-Object System.Collections.Generic.List[string]
$bat.Add('@echo off')
$bat.Add("call `"$vcvars`" >nul")
if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) { }
$bat.Add("cd /d `"$root`"")
$bat.Add('if errorlevel 1 exit /b 1')

function Add-Line([string]$line) { $bat.Add($line) }
function Add-Check { Add-Line 'if errorlevel 1 exit /b 1' }

# Build-time packer for embedded resources. It is a build utility only and is
# not shipped; see tools/rcpack.cpp for the tiny PKR1 container format.
Add-Line 'echo [build] resource packer'
Add-Line "cl $toolFlags /Fo:build\obj\ /Fe:build\bin\rcpack.exe tools\rcpack.cpp"
Add-Check

if ($Target -in @('all', 'sfx')) {
    Add-Line 'echo [build] self-extracting stub'
    # Compress the engine DLL and console host before the resource compiler
    # embeds them. The runtime decompresses on demand into its temp folder.
    Add-Line 'build\bin\rcpack.exe third_party\7zip\7z.exe build\res\7z_exe.pkr'
    Add-Check
    Add-Line 'build\bin\rcpack.exe third_party\7zip\7z.dll build\res\7z_dll.pkr'
    Add-Check
    Add-Line 'rc /nologo /fo build\obj\sfx.res sfx\sfx.rc'
    Add-Check
    Add-Line "cl $flags /Fo:build\obj\ /Fe:build\bin\PackedSFX.exe sfx\main.cpp common\json.cpp common\util.cpp common\config.cpp common\process.cpp common\image.cpp build\obj\sfx.res /link $linkFlags $libs"
    Add-Check
    # The builder embeds a compressed copy of this complete template.
    Add-Line 'build\bin\rcpack.exe build\bin\PackedSFX.exe build\res\sfx_template.pkr'
    Add-Check
}

if ($Target -in @('all', 'builder')) {
    # `all` builds the stub in this same batch before the builder resource
    # compiler reads it.  Only a standalone builder build needs an existing
    # template to be present up front.
    if ($Target -eq 'builder' -and -not (Test-Path (Join-Path $bin 'PackedSFX.exe'))) { throw 'Build the sfx target first (PackedSFX.exe template missing).' }
    if ($Target -eq 'builder') {
        Add-Line 'build\bin\rcpack.exe build\bin\PackedSFX.exe build\res\sfx_template.pkr'
        Add-Check
    }
    Add-Line 'echo [build] builder application'
    Add-Line 'rc /nologo /fo build\obj\builder.res builder\builder.rc'
    Add-Check
    $builderSources = (Get-ChildItem (Join-Path $root 'builder') -Filter *.cpp | Sort-Object Name | ForEach-Object { 'builder\' + $_.Name }) -join ' '
    $commonSources = 'common\json.cpp common\util.cpp common\config.cpp common\process.cpp common\peicon.cpp common\packer.cpp common\image.cpp'
    Add-Line "cl $flags /Fo:build\obj\ /Fe:build\bin\Packed.exe $builderSources $commonSources build\obj\builder.res /link $linkFlags $libs"
    Add-Check
    Add-Line 'copy /y build\bin\Packed.exe dist\Packed.exe >nul'
    Add-Check
    Add-Line 'copy /y build\bin\PackedSFX.exe dist\PackedSFX-template.exe >nul'
    Add-Check
}

$batPath = Join-Path $build ('build_' + $Target + '.bat')
Set-Content -LiteralPath $batPath -Value $bat -Encoding oem
& cmd.exe /d /c $batPath
if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE" }
Write-Host "[build] done: $Target"
