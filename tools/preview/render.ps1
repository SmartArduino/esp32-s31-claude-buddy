<#
.SYNOPSIS
  Render the firmware UI on a PC (no board needed) and regenerate docs/images.

.DESCRIPTION
  Compiles main/ui/*.c + LVGL with MSVC against small ESP-IDF stubs, runs a
  scripted Claude session, then converts the frames to PNG stills, hero.png and
  demo.gif with frames.py (pip install pillow numpy).

  LVGL comes from managed_components/lvgl__lvgl, which appears after the first
  firmware build (tools/build.ps1 puts it in its work folder).

.EXAMPLE
  .\tools\preview\render.ps1
  .\tools\preview\render.ps1 -LvglDir C:\src\lvgl
#>
param(
    [string]$LvglDir,
    [string]$OutDir,
    [string]$WorkDir = (Join-Path $env:TEMP 's31-buddy-preview')
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$root = Split-Path -Parent (Split-Path -Parent $here)
if (-not $OutDir) { $OutDir = Join-Path $root 'docs\images' }
if (-not $LvglDir) {
    $candidates = @(
        (Join-Path $root 'managed_components\lvgl__lvgl'),
        (Join-Path $env:USERPROFILE 'esp-build\s31-claude-buddy\managed_components\lvgl__lvgl')
    )
    $LvglDir = $candidates | Where-Object { Test-Path (Join-Path $_ 'lvgl.h') } | Select-Object -First 1
    if (-not $LvglDir) { throw 'LVGL not found: build the firmware once, or pass -LvglDir' }
}

# MSVC environment
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with the C++ workload is required' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
}

New-Item -ItemType Directory -Force $WorkDir, "$WorkDir\obj" | Out-Null
$sources = @(Get-ChildItem -Recurse -Filter *.c (Join-Path $LvglDir 'src') | ForEach-Object FullName)
$sources += (Join-Path $here 'preview.c'), (Join-Path $root 'main\ui\ui.c'), (Join-Path $root 'main\ui\mascot.c'), (Join-Path $root 'main\fonts\font_noto_sc_16.c')
$rsp = Join-Path $WorkDir 'cl.rsp'
$lines = @(
    '/nologo', '/O2', '/MP', '/std:c11', '/utf-8', '/W0',
    '/DLV_CONF_INCLUDE_SIMPLE', '/D_CRT_SECURE_NO_WARNINGS',
    "/I`"$here`"", "/I`"$here\stubs`"", "/I`"$LvglDir`"",
    "/I`"$root\main\ui`"", "/I`"$root\main\buddy`"",
    "/FI`"$here\stubs\compat.h`"",
    "/Fo`"$WorkDir\obj\\`"", "/Fe`"$WorkDir\preview.exe`""
) + ($sources | ForEach-Object { "`"$_`"" })
# UTF-16 so cl reads non-ASCII paths correctly
[IO.File]::WriteAllLines($rsp, $lines, [Text.Encoding]::Unicode)
cl "@$rsp" | Where-Object { $_ -match 'error|warning C4013' }
if ($LASTEXITCODE) { throw "compile failed ($LASTEXITCODE)" }

& "$WorkDir\preview.exe" "$WorkDir\frames.raw" "$WorkDir\stills.txt"
if ($LASTEXITCODE) { throw "preview failed ($LASTEXITCODE)" }
python (Join-Path $here 'frames.py') "$WorkDir\frames.raw" "$WorkDir\stills.txt" $OutDir
