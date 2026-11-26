param(
    [Parameter(Mandatory = $true)]
    [string]$GameDirectory,
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '..\build'),
    [string]$BackupDirectory = (Join-Path $PSScriptRoot '..\backups')
)
$ErrorActionPreference = 'Stop'
$source = Join-Path $BuildDirectory 'LobbyScreening.dll'
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "DLL not found: $source" }
if (-not (Test-Path -LiteralPath $GameDirectory -PathType Container)) { throw "Game directory not found: $GameDirectory" }
$gameRoot = (Resolve-Path -LiteralPath $GameDirectory).ProviderPath
if (-not (Test-Path -LiteralPath (Join-Path $gameRoot 'left4dead2.exe') -PathType Leaf)) { throw "Not a Left 4 Dead 2 directory: $gameRoot" }
$pluginDirectory = Join-Path $gameRoot 'bin\neko\plugins'
if (-not (Test-Path -LiteralPath $pluginDirectory -PathType Container)) { throw "L4N plugin directory not found: $pluginDirectory" }
if (Get-Process -Name 'left4dead2' -ErrorAction SilentlyContinue) { throw 'Close Left 4 Dead 2 before installing the plugin.' }
$target = Join-Path $pluginDirectory 'LobbyScreening.dll'
if (Test-Path -LiteralPath $target -PathType Leaf) {
    $file = [System.IO.File]::Open($target, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)
    $file.Dispose()
    New-Item -ItemType Directory -Path $BackupDirectory -Force | Out-Null
    $backup = Join-Path $BackupDirectory ("LobbyScreening-{0}.dll" -f (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
    Copy-Item -LiteralPath $target -Destination $backup -ErrorAction Stop
    Write-Host "Backup: $backup"
}
Copy-Item -LiteralPath $source -Destination $target -Force -ErrorAction Stop
Write-Host "Installed: $target"
Get-FileHash -Algorithm SHA256 -LiteralPath $target | Format-List Hash,Path
