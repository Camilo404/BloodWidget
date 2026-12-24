param([switch]$SkipTests)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$msvc = (Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object { [version]$_.Name } | Select-Object -Last 1).FullName

$sdk = "$env:LOCALAPPDATA\Programs\WindowsSdk-10.0.26100"
if (Test-Path $sdk) {
    $headers = "$sdk\Include"
    $ucrt, $um = "$sdk\Lib\ucrt", "$sdk\Lib\um"
} else {
    $kits = "${env:ProgramFiles(x86)}\Windows Kits\10"
    $newest = Get-ChildItem "$kits\Include" -Directory -Filter '10.*' | Where-Object { Test-Path "$($_.FullName)\um\windows.h" } |
        Sort-Object { [version]$_.Name } | Select-Object -Last 1
    if (-not $newest) { throw 'No Windows SDK found. See the requirements in README.md.' }
    $headers = $newest.FullName
    $ucrt, $um = "$kits\Lib\$($newest.Name)\ucrt\x64", "$kits\Lib\$($newest.Name)\um\x64"
}
$env:VCToolsInstallDir = "$msvc\"
$env:INCLUDE = "$msvc\include;$headers\ucrt;$headers\shared;$headers\um;$headers\winrt"
$env:LIB = "$msvc\lib\x64;$ucrt;$um"

if (-not $SkipTests) {
    $tests = Join-Path ([IO.Path]::GetTempPath()) "blood-widget-tests-$PID.exe"
    try {
        clang -O1 -Wall -Wextra native\tests.c -lole32 -lwinhttp -lshell32 -o $tests
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & $tests
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    } finally {
        if (Test-Path $tests) { Remove-Item $tests }
    }
    blood test
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

# Blood asks the linker for the Visual C++ runtime as a DLL. These copies under the same names put it inside the program.
$runtime = Join-Path ([IO.Path]::GetTempPath()) "blood-widget-runtime-$PID"
$libs, $options = $env:LIB, $env:LINK
try {
    New-Item -ItemType Directory $runtime | Out-Null
    Copy-Item "$msvc\lib\x64\libcmt.lib" "$runtime\msvcrt.lib"
    Copy-Item "$msvc\lib\x64\libvcruntime.lib" "$runtime\vcruntime.lib"
    $env:LIB = "$runtime;$libs"
    $env:LINK = '/nodefaultlib:libcmt.lib /nodefaultlib:libvcruntime.lib /nodefaultlib:libucrt.lib'
    blood build testblood.main -o widget.exe
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
} finally {
    $env:LIB, $env:LINK = $libs, $options
    if (Test-Path $runtime) { Remove-Item -Recurse $runtime }
}

$exe = "$PSScriptRoot\widget.exe"
$bytes = [IO.File]::ReadAllBytes($exe)
if ([Text.Encoding]::ASCII.GetString($bytes) -match 'VCRUNTIME140') { throw 'widget.exe still needs VCRUNTIME140.dll.' }
$bytes[[BitConverter]::ToInt32($bytes, 0x3c) + 0x5c] = 2
[IO.File]::WriteAllBytes($exe, $bytes)
