param([switch]$SkipTests, [switch]$Installer)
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
$rc = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\rc.exe" | Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
if (-not $rc) { throw 'No resource compiler (rc.exe) found. It comes with the Windows SDK.' }
$version = [regex]::Match((Get-Content package.blood -Raw), 'version: "(\d+\.\d+\.\d+)"').Groups[1].Value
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
# Blood also adds a version of its own. The linker keeps the first one it reads, which is ours.
$runtime = Join-Path ([IO.Path]::GetTempPath()) "blood-widget-runtime-$PID"
$libs, $options = $env:LIB, $env:LINK
try {
    New-Item -ItemType Directory $runtime | Out-Null
    Copy-Item "$msvc\lib\x64\libcmt.lib" "$runtime\msvcrt.lib"
    Copy-Item "$msvc\lib\x64\libvcruntime.lib" "$runtime\vcruntime.lib"
    [IO.File]::WriteAllText("$runtime\version.h", "#define VERSION_NUMBERS $($version.Replace('.', ',')),0`n#define VERSION_TEXT `"$version`"`n")
    & $rc.FullName /nologo /i $runtime /fo "$runtime\widget.res" installer\widget.rc
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $env:LIB = "$runtime;$libs"
    $env:LINK = "/nodefaultlib:libcmt.lib /nodefaultlib:libvcruntime.lib /nodefaultlib:libucrt.lib /force:multipleres `"$runtime\widget.res`""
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
$told = [Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductVersion
if ($told -ne $version) { throw "widget.exe says it is version '$told', not $version." }

if ($Installer) {
    $places = "$env:ISCC", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
    $iscc = $places | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 not found. Install it, or set ISCC to the path of ISCC.exe.' }
    & $iscc /Qp "/DVersion=$version" installer\setup.iss
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
