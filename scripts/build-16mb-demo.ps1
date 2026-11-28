[CmdletBinding()]
param(
    # Versions of the 16 MB demo image. Keep the major at 0 (docs/software-limitations.md #20).
    # The first one is flashed over the programmer; every later one is an update file.
    [ValidatePattern('^0(?:\.(?:0|[1-9][0-9]{0,9})){3}$')]
    [string[]]$Versions = @('0.3.0.0', '0.4.0.0'),
    # Extra make variables, for example 'CC35_DEMO=0' for the plain product.
    [string[]]$MakeVariables = @('CC35_DEMO=1'),
    [switch]$SkipBuild
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    if ($Versions.Count -lt 2) { throw 'Give at least two versions: one to flash, one to install.' }
    foreach ($version in $Versions) {
        if (-not $SkipBuild) {
            $variables = @($MakeVariables) + @('CC35_FLASH_MB=16', "VERSION=$version")
            & powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables ($variables -join ' ')
            if ($LASTEXITCODE) { throw "Build failed for $version" }
        }
    }
    $out = Join-Path $repo 'build/mb16'
    # Every later version becomes an update file for the board that runs the first one.
    foreach ($version in $Versions[1..($Versions.Count - 1)]) {
        $image = Join-Path $out "$version/toolbox/primary_vendor_image.sign.bin"
        if (-not (Test-Path -LiteralPath $image)) { throw "Missing signed image $image" }
        $siv = Join-Path $out "update-$version.siv"
        & python -B tools/siv_pack.py encrypt $image $siv --demo-key --chunk 4096
        if ($LASTEXITCODE) { throw "Pack failed for $version" }
    }
    # Tampered copies of the newest file. Chunk 0 fails before the slot erase starts, so the board answers
    # reason=tag at once and nothing is written. The late copy changes chunk 1: the board erases the slot,
    # fails the second chunk, cancels and cleans (a second erase), and the old image keeps running.
    $newest = $Versions[-1]
    $good = Join-Path $out "update-$newest.siv"
    & python -B tools/siv_pack.py corrupt $good (Join-Path $out "update-$newest-tampered.siv") --flip c --index 0
    if ($LASTEXITCODE) { throw 'Tampered copy failed' }
    & python -B tools/siv_pack.py corrupt $good (Join-Path $out "update-$newest-tampered-late.siv") --flip c --index 1
    if ($LASTEXITCODE) { throw 'Late tampered copy failed' }
    Write-Host "Flash version $($Versions[0]) with scripts/flash-16mb.ps1 -Version $($Versions[0]); update files are in $out"
    Get-ChildItem -LiteralPath $out -Filter '*.siv' | ForEach-Object { Write-Host ("{0}: {1} bytes" -f $_.FullName, $_.Length) }
}
catch {
    Write-Host ('BUILD-16MB-DEMO error: ' + $_.Exception.Message)
    exit 1
}
finally { Pop-Location }
