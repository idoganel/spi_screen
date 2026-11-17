[CmdletBinding()]
param(
    # Label for the report column, e.g. the build variant ("wifi0", "wifi1").
    [string]$Variant = 'default',
    [string]$Map = 'build/fw/spi_screen.map',
    # Write to docs/memory-map.md (between the generated markers) instead of stdout.
    [switch]$Document
)
$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent $PSScriptRoot
Push-Location $repo_root
try {
    if (-not (Test-Path -LiteralPath $Map -PathType Leaf)) { throw "Missing $Map; run scripts/build-fw.ps1 first." }
    $commit = (& git rev-parse --short HEAD).Trim()
    $arguments = @('-B', 'tools/memmap.py', '--map', $Map, '--variant', $Variant, '--commit', $commit)
    if ($Document) { $arguments += @('--document', 'docs/memory-map.md') }
    & python @arguments
    exit $LASTEXITCODE
}
finally { Pop-Location }
