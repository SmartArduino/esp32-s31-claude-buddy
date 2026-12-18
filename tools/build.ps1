<#
.SYNOPSIS
  Build / flash / monitor S31 Buddy with ESP-IDF, even from a folder whose path
  contains non-ASCII characters (e.g. "S31开发板").

.DESCRIPTION
  ESP-IDF's toolchain (ccache, gcc response files) breaks on non-ASCII paths.
  This script mirrors the project sources to an ASCII-only work folder, runs
  idf.py there, and copies sdkconfig / dependencies.lock back afterwards.

.EXAMPLE
  .\tools\build.ps1                       # build
  .\tools\build.ps1 flash monitor -Port COM7
  .\tools\build.ps1 menuconfig
#>
param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Actions = @('build'),
    [string]$Port,
    [string]$WorkDir = (Join-Path $env:USERPROFILE 'esp-build\s31-claude-buddy'),
    [string]$IdfProfile = 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
)
$ErrorActionPreference = 'Stop'

$src = Split-Path -Parent $PSScriptRoot
if ($WorkDir -match '[^\x00-\x7F]' -or $WorkDir -match ' ') {
    throw "WorkDir must be ASCII-only without spaces: $WorkDir"
}
New-Item -ItemType Directory -Force $WorkDir | Out-Null

# Mirror sources. Excluded folders are neither copied nor purged in WorkDir.
robocopy $src $WorkDir /MIR /XD build managed_components .git /XF build.log sdkconfig.old /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE)" }

. $IdfProfile *> $null
Push-Location $WorkDir
try {
    $targetOk = (Test-Path sdkconfig) -and (Select-String -Path sdkconfig -Pattern '^CONFIG_IDF_TARGET="esp32s31"' -Quiet)
    if (-not $targetOk) {
        idf.py --preview set-target esp32s31
        if ($LASTEXITCODE) { throw "set-target failed" }
    }
    $idfArgs = @('--preview')
    if ($Port) { $idfArgs += @('-p', $Port) }
    idf.py @idfArgs @Actions
    $rc = $LASTEXITCODE
} finally {
    Pop-Location
}

# Keep configuration changes (menuconfig, component lock) with the sources.
foreach ($f in 'sdkconfig', 'dependencies.lock') {
    $from = Join-Path $WorkDir $f
    if (Test-Path $from) { Copy-Item $from (Join-Path $src $f) -Force }
}
Write-Host "Work folder: $WorkDir   (firmware in $WorkDir\build)"
exit $rc
