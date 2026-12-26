param(
    [ValidateSet('amd64','i386','all')]
    [string]$Arch = 'all',
    [string]$Password = 'HVCPTestSign!'
)

# Sign the prebuilt HVCP driver packages with the test certificate shipped in
# this directory. For each selected architecture:
#   1. embed-sign HVCPDriver.dll
#   2. run Inf2Cat to generate WUDF.cat
#   3. sign WUDF.cat
# The private key is a deliberately public test key: do NOT use this package
# for production distribution.

$ErrorActionPreference = 'Stop'
$certDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$prebuiltDir = Split-Path -Parent $certDir
$pfx = Join-Path $certDir 'HVCPTestSign.pfx'
$cer = Join-Path $certDir 'HVCPTestSign.cer'

if (-not (Test-Path -LiteralPath $pfx)) { throw "Certificate file not found: $pfx" }
if (-not (Test-Path -LiteralPath $cer)) { throw "Certificate file not found: $cer" }

function Find-KitTool([string]$relativePath) {
    $base = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    if (Test-Path $base) {
        $versions = Get-ChildItem -Path $base -Directory -Filter '10.*' | Sort-Object Name -Descending
        foreach ($v in $versions) {
            $p = Join-Path $v.FullName $relativePath
            if (Test-Path $p) { return $p }
        }
    }
    return $null
}

$inf2Cat = Find-KitTool 'x86\Inf2Cat.exe'
if (-not $inf2Cat) { $inf2Cat = 'C:\WinDDK\7600.16385.1\bin\SelfSign\Inf2Cat.exe' }

$signTool = Find-KitTool 'x64\signtool.exe'
if (-not $signTool) { $signTool = Find-KitTool 'x86\signtool.exe' }
if (-not $signTool) { $signTool = 'C:\WinDDK\7600.16385.1\bin\amd64\SignTool.exe' }

Write-Output "Inf2Cat: $inf2Cat"
Write-Output "SignTool: $signTool"
if (-not (Test-Path -LiteralPath $inf2Cat)) { throw "Inf2Cat.exe not found: $inf2Cat" }
if (-not (Test-Path -LiteralPath $signTool)) { throw "signtool.exe not found: $signTool" }

$cert = New-Object -TypeName System.Security.Cryptography.X509Certificates.X509Certificate2 -ArgumentList $cer
$expectedThumbprint = $cert.Thumbprint
Write-Output "Signing certificate: $($cert.Subject), thumbprint=$expectedThumbprint"

$osAmd64 = '7_X64,8_X64,6_3_X64,10_X64,10_AU_X64,10_RS2_X64,10_RS3_X64,10_RS4_X64,10_RS5_X64,10_19H1_X64,10_VB_X64,10_CO_X64,10_NI_X64,10_GE_X64'
$osI386 = 'XP_X86,7_X86,8_X86,6_3_X86,10_X86,10_AU_X86,10_RS2_X86,10_RS3_X86,10_RS4_X86,10_RS5_X86,10_19H1_X86,10_VB_X86'

$targets = @($Arch)
if ($Arch -eq 'all') { $targets = @('amd64','i386') }

function Invoke-SignFile([string]$filePath) {
    & $signTool sign /fd sha256 /f $pfx /p $Password /v $filePath
    if ($LASTEXITCODE -ne 0) { throw "signtool sign failed for $filePath (exit=$LASTEXITCODE)" }
}

foreach ($name in $targets) {
    $dir = Join-Path $prebuiltDir $name
    $dll = Join-Path $dir 'HVCPDriver.dll'
    $inf = Join-Path $dir 'HVCPDriver.inf'
    if (-not (Test-Path -LiteralPath $dll)) { throw "Missing driver DLL: $dll" }
    if (-not (Test-Path -LiteralPath $inf)) { throw "Missing driver INF: $inf" }

    if ($name -eq 'amd64') { $osList = $osAmd64 } else { $osList = $osI386 }

    Write-Output "--- Signing $name driver package ---"
    Invoke-SignFile $dll

    & $inf2Cat /driver:$dir /os:$osList
    if ($LASTEXITCODE -ne 0) { throw "Inf2Cat failed for $dir (exit=$LASTEXITCODE)" }

    $cats = @(Get-ChildItem -LiteralPath $dir -Filter '*.cat')
    if ($cats.Count -ne 1) { throw "Expected exactly one catalog in $dir, found $($cats.Count)" }

    $wfCat = Join-Path $dir 'WUDF.cat'
    if ($cats[0].Name -cne 'WUDF.cat') {
        $tmpCat = Join-Path $dir 'HVCP_signing.tmp'
        Move-Item -LiteralPath $cats[0].FullName -Destination $tmpCat -Force
        Move-Item -LiteralPath $tmpCat -Destination $wfCat -Force
    }
    if (-not (Test-Path -LiteralPath $wfCat)) { throw "Catalog was not created: $wfCat" }

    Invoke-SignFile $wfCat

    Write-Output ("SIGNED " + $dll)
    Write-Output ("SIGNED " + $wfCat)
}

Write-Output ("Signing certificate thumbprint=" + $expectedThumbprint)
Write-Output "To verify trust on this machine, import the .cer with install.cmd or inspect it with signtool verify."
Write-Output 'SELFSIGN_OK'
exit 0
