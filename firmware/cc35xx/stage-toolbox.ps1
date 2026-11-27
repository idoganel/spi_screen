[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Source,
      [Parameter(Mandatory=$true)][string]$Destination)
$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$expected = [IO.Path]::GetFullPath((Join-Path $repo_root 'build/fw/toolbox-runtime'))
if ([IO.Path]::GetFullPath($Destination) -ne $expected) {
    throw "Toolbox runtime must stay in $expected"
}
foreach ($path in @((Join-Path $repo_root 'build'), (Join-Path $repo_root 'build/fw'), $expected)) {
    if (Test-Path -LiteralPath $path) {
        $item = Get-Item -LiteralPath $path -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Toolbox staging requires a regular directory: $path"
        }
    }
}
if ((Test-Path -LiteralPath $expected) -and
    (Get-ChildItem -LiteralPath $expected -Recurse -Force -Attributes ReparsePoint | Select-Object -First 1)) {
    throw "Redirected files in Toolbox runtime: $expected"
}
# The frozen Toolbox executable can write installation-relative logs/cache.
# Run a private copy so the reference installation is never a write target.
New-Item -ItemType Directory -Path $Destination -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $Source 'simplelink-wifi-toolbox.exe') -Destination $Destination -Force
foreach ($directory in @('.metadata', 'source', 'scripts', 'flash-images-builder',
                          'ini-composer', 'programmer', 'utility')) {
    Copy-Item -LiteralPath (Join-Path $Source $directory) -Destination $Destination -Recurse -Force
}
