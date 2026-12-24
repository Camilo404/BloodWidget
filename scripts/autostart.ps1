param([switch]$Remove)
$root = Split-Path $PSScriptRoot
$link = Join-Path ([Environment]::GetFolderPath('Startup')) 'Blood Widget.lnk'
if ($Remove) {
    if (Test-Path $link) { Remove-Item $link }
    'El widget ya no arranca con Windows.'
    exit
}
$s = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
$s.TargetPath = "$root\widget.exe"
$s.WorkingDirectory = $root
$s.Save()
"El widget arrancará con Windows: $link"
