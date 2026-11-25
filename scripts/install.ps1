param([string]$BuildDirectory = (Join-Path $PSScriptRoot '..\build'))
$ErrorActionPreference = 'Stop'
$source = Join-Path $BuildDirectory 'LobbyScreening.dll'
$target = 'E:\SteamLibrary\steamapps\common\Left 4 Dead 2\bin\neko\plugins\LobbyScreening.dll'
$legacy = 'E:\SteamLibrary\steamapps\common\Left 4 Dead 2\bin\neko\plugins\LobbyShield.dll'
$legacyData = 'E:\SteamLibrary\steamapps\common\Left 4 Dead 2\bin\neko\LobbyShield'
$newData = 'E:\SteamLibrary\steamapps\common\Left 4 Dead 2\bin\neko\LobbyScreening'
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "DLL not found: $source" }
if (-not (Test-Path -LiteralPath (Split-Path -Parent $target) -PathType Container)) { throw "Plugin directory not found: $target" }
if (Get-Process -Name 'left4dead2' -ErrorAction SilentlyContinue) { throw 'Close Left 4 Dead 2 before installing the plugin.' }
$backupDirectory = Join-Path $PSScriptRoot '..\backups'
foreach ($existing in @($target, $legacy)) {
    if (Test-Path -LiteralPath $existing -PathType Leaf) {
        $file = [System.IO.File]::Open($existing, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)
        $file.Dispose()
        New-Item -ItemType Directory -Path $backupDirectory -Force | Out-Null
        $backup = Join-Path $backupDirectory ("{0}-{1}.dll" -f [System.IO.Path]::GetFileNameWithoutExtension($existing), (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
        Copy-Item -LiteralPath $existing -Destination $backup -ErrorAction Stop
        Write-Host "Backup: $backup"
    }
}
Copy-Item -LiteralPath $source -Destination $target -Force -ErrorAction Stop
if (Test-Path -LiteralPath $legacy -PathType Leaf) { Remove-Item -LiteralPath $legacy -ErrorAction Stop; Write-Host "Retired: $legacy" }
if ((Test-Path -LiteralPath $legacyData -PathType Container) -and -not (Test-Path -LiteralPath $newData)) {
    $resolvedLegacy = (Resolve-Path -LiteralPath $legacyData).Path
    $resolvedParent = (Resolve-Path -LiteralPath (Split-Path -Parent $newData)).Path
    if (-not [string]::Equals([System.IO.Path]::GetDirectoryName($resolvedLegacy), $resolvedParent, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw 'The legacy data path resolves outside the intended directory.'
    }
    Move-Item -LiteralPath $resolvedLegacy -Destination (Join-Path $resolvedParent 'LobbyScreening') -ErrorAction Stop
    Write-Host "Renamed data directory: $newData"
}
Write-Host "Installed: $target"
Get-FileHash -Algorithm SHA256 -LiteralPath $target | Format-List Hash,Path
