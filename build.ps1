param([switch]$SkipTests)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$msvc = (Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object { [version]$_.Name } | Select-Object -Last 1).FullName

$sdk = "$env:LOCALAPPDATA\Programs\WindowsSdk-10.0.26100"
$env:VCToolsInstallDir = "$msvc\"
$env:INCLUDE = "$msvc\include;$sdk\Include\ucrt;$sdk\Include\shared;$sdk\Include\um;$sdk\Include\winrt"
$env:LIB = "$msvc\lib\x64;$sdk\Lib\ucrt;$sdk\Lib\um"

if (-not $SkipTests) {
    $tests = Join-Path ([IO.Path]::GetTempPath()) "blood-widget-tests-$PID.exe"
    try {
        clang -O1 -Wall -Wextra native\tests.c -lole32 -o $tests
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & $tests
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    } finally {
        if (Test-Path $tests) { Remove-Item $tests }
    }
    blood test
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
blood build testblood.main -o widget.exe
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$exe = "$PSScriptRoot\widget.exe"
$bytes = [IO.File]::ReadAllBytes($exe)
$bytes[[BitConverter]::ToInt32($bytes, 0x3c) + 0x5c] = 2
[IO.File]::WriteAllBytes($exe, $bytes)
