[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('x64', 'x86')]
    [string]$Architecture,

    [string]$OutputDirectory = '',

    [string]$WorkDirectory = ''
)

$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent (Split-Path -Parent $scriptDir)

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path $repoRoot 'dist'
}
if ([string]::IsNullOrWhiteSpace($WorkDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:RUNNER_TEMP)) {
        $tempRoot = [System.IO.Path]::GetTempPath()
    } else {
        $tempRoot = $env:RUNNER_TEMP
    }
    $WorkDirectory = Join-Path $tempRoot "hvcp-snapshot-$Architecture"
}

if ($Architecture -eq 'x64') {
    $cmakeArchitecture = 'x64'
} else {
    $cmakeArchitecture = 'Win32'
}

$workRoot = [System.IO.Path]::GetFullPath($WorkDirectory)
$outputRoot = [System.IO.Path]::GetFullPath($OutputDirectory)
$stage = Join-Path $workRoot 'stage'
$buildRoot = Join-Path $workRoot 'build'

if (Test-Path -LiteralPath $workRoot) {
    Remove-Item -LiteralPath $workRoot -Recurse -Force
}
if (-not (Test-Path -LiteralPath $outputRoot)) {
    New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
}
New-Item -ItemType Directory -Path $buildRoot -Force | Out-Null
New-Item -ItemType Directory -Path $stage -Force | Out-Null

function Invoke-CheckedCMake {
    param(
        [Parameter(Mandatory = $true)]
        [string[]]$Arguments
    )

    Write-Output ("+ cmake " + ($Arguments -join ' '))
    & cmake @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "cmake failed with exit code $LASTEXITCODE"
    }
}

# ---------------------------------------------------------------------------
# Build and install HVCP library.
# ---------------------------------------------------------------------------
Write-Output "=== Building lib for $Architecture ==="
$libSource = Join-Path $repoRoot 'lib'
$libBuild = Join-Path $buildRoot 'lib'
$libPrefix = Join-Path $stage 'lib'

Invoke-CheckedCMake -Arguments @('-S', $libSource, '-B', $libBuild, '-A', $cmakeArchitecture,
    "-DCMAKE_INSTALL_PREFIX=$libPrefix")
Invoke-CheckedCMake -Arguments @('--build', $libBuild, '--config', 'Release', '--parallel')
Invoke-CheckedCMake -Arguments @('--install', $libBuild, '--config', 'Release')

if (-not (Test-Path -LiteralPath (Join-Path $libPrefix 'include\HVCPControl.h'))) {
    throw "lib install did not contain include\HVCPControl.h"
}

# ---------------------------------------------------------------------------
# Scan only direct children of apps. A child directory with CMakeLists.txt is
# an app; its directory name is the app name. Build and install each app into
# apps\<app name> inside the snapshot.
# ---------------------------------------------------------------------------
Write-Output "=== Scanning apps ==="
$appsRoot = Join-Path $repoRoot 'apps'
$apps = @(Get-ChildItem -LiteralPath $appsRoot -Directory |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'CMakeLists.txt') -PathType Leaf } |
    Sort-Object Name)

if ($apps.Count -eq 0) {
    throw "No app directories containing CMakeLists.txt found under $appsRoot"
}

Write-Output ("Apps: " + (($apps | ForEach-Object { $_.Name }) -join ', '))

foreach ($app in $apps) {
    $appName = $app.Name
    Write-Output "=== Building app $appName for $Architecture ==="

    $appBuild = Join-Path (Join-Path $buildRoot 'apps') $appName
    $appPrefix = Join-Path (Join-Path $stage 'apps') $appName

    Invoke-CheckedCMake -Arguments @('-S', $app.FullName, '-B', $appBuild, '-A', $cmakeArchitecture,
        "-DCMAKE_INSTALL_PREFIX=$appPrefix")
    Invoke-CheckedCMake -Arguments @('--build', $appBuild, '--config', 'Release', '--parallel')
    Invoke-CheckedCMake -Arguments @('--install', $appBuild, '--config', 'Release')

    $installed = @(Get-ChildItem -LiteralPath $appPrefix -Recurse -File -ErrorAction SilentlyContinue)
    if ($installed.Count -eq 0) {
        throw "App $appName did not install any files"
    }
}

# ---------------------------------------------------------------------------
# Copy only drv\prebuilt into the snapshot.
# ---------------------------------------------------------------------------
Write-Output "=== Staging drv\prebuilt ==="
$prebuiltSource = Join-Path $repoRoot 'drv\prebuilt'
$drvStage = Join-Path $stage 'drv'
New-Item -ItemType Directory -Path $drvStage -Force | Out-Null
Copy-Item -LiteralPath $prebuiltSource -Destination $drvStage -Recurse -Force

# ---------------------------------------------------------------------------
# Create HVCP-snapshot-<architecture>.zip.
# ---------------------------------------------------------------------------
$zipName = "HVCP-snapshot-$Architecture.zip"
$zipPath = Join-Path $outputRoot $zipName
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}

Write-Output "=== Creating $zipName ==="
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zipPath -CompressionLevel Optimal -Force

if (-not (Test-Path -LiteralPath $zipPath)) {
    throw "Snapshot archive was not created: $zipPath"
}

$zipLength = (Get-Item -LiteralPath $zipPath).Length
Write-Output ("SNAPSHOT_OK: " + $zipPath + " (" + $zipLength + " bytes)")
