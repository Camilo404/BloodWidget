# Prueba y compila el widget. Uso: .\build.ps1 [-SkipTests]
param([switch]$SkipTests)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$msvc = (Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object { [version]$_.Name } | Select-Object -Last 1).FullName

# La librería ui necesita un SDK de Windows más nuevo que el 19041 instalado. Este viene de los
# paquetes NuGet Microsoft.Windows.SDK.CPP y Microsoft.Windows.SDK.CPP.x64, versión 10.0.26100.9457.
$sdk = "$env:LOCALAPPDATA\Programs\WindowsSdk-10.0.26100"
$env:VCToolsInstallDir = "$msvc\"
$env:INCLUDE = "$msvc\include;$sdk\Include\ucrt;$sdk\Include\shared;$sdk\Include\um;$sdk\Include\winrt"
$env:LIB = "$msvc\lib\x64;$sdk\Lib\ucrt;$sdk\Lib\um"

if (-not $SkipTests) {
    blood test
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
blood build testblood.main -o widget.exe
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Blood genera programas de consola. Esto cambia el tipo a "ventana" en la cabecera del .exe,
# para que no se abra una consola negra junto al widget (como hace editbin /SUBSYSTEM:WINDOWS).
$exe = "$PSScriptRoot\widget.exe"
$bytes = [IO.File]::ReadAllBytes($exe)
$bytes[[BitConverter]::ToInt32($bytes, 0x3c) + 0x5c] = 2
[IO.File]::WriteAllBytes($exe, $bytes)
