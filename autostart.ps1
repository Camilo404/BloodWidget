param([switch]$Remove)
$link = Join-Path ([Environment]::GetFolderPath('Startup')) 'Blood Widget.lnk'
if ($Remove) {
    if (Test-Path $link) { Remove-Item $link }
    'El widget ya no arranca con Windows.'
    exit
}
$s = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
$s.TargetPath = "$PSScriptRoot\widget.exe"
$s.WorkingDirectory = $PSScriptRoot
$s.Save()
"El widget arrancará con Windows: $link"
