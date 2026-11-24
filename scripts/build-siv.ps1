[CmdletBinding()]
param(
    [ValidatePattern('^(0|[1-9][0-9]{0,9})(\.(0|[1-9][0-9]{0,9})){3}$')]
    [string]$Version = '1.0.0.0'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$root = Join-Path $repo 'build'
$base = Join-Path $root 'siv'
$build = Join-Path $base $Version
$fw = Join-Path $root 'fw'
$runtime = Join-Path $fw 'toolbox-runtime'
$temp = Join-Path $build 'temp'
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP
$code = 1

Push-Location $repo
try {
    $limits = @(255, 255, 65535, 4294967295)
    $parts = $Version.Split('.')
    for ($i = 0; $i -lt 4; $i++) {
        if ([long]$parts[$i] -gt $limits[$i]) { throw 'Version component out of range.' }
    }
    foreach ($dir in @($root, $base, $build, $temp, $fw, $runtime)) {
        if (-not [IO.Path]::GetFullPath($dir).StartsWith($repo + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw "Path escapes workspace: $dir"
        }
        if (Test-Path -LiteralPath $dir) {
            $item = Get-Item -LiteralPath $dir -Force
            if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Build path must be a regular directory: $dir"
            }
        }
    }
    foreach ($dir in @($build, $runtime)) {
        if (Test-Path -LiteralPath $dir) {
            $links = Get-ChildItem -LiteralPath $dir -Force -Recurse -Attributes ReparsePoint
            if ($links) { throw "Redirected build paths under $dir" }
        }
    }
    New-Item -ItemType Directory -Path $temp -Force | Out-Null
    $env:TEMP = $temp
    $env:TMP = $temp
    $make = $env:GMAKE
    if (-not $make) { $make = 'C:/ti/ccs2100/ccs/utils/bin/gmake.exe' }
    $toolbox = $env:SIMPLELINK_WIFI_TOOLBOX_INSTALL_DIR
    if (-not $toolbox) { $toolbox = 'C:/ti/simplelink_wifi_toolbox_win_4_3_23' }
    if (-not (Test-Path -LiteralPath (Join-Path $runtime 'scripts/makefile') -PathType Leaf)) {
        & powershell -NoProfile -ExecutionPolicy Bypass -File firmware/cc35xx/stage-toolbox.ps1 -Source $toolbox -Destination $runtime
        if ($LASTEXITCODE) { throw 'Toolbox staging failed.' }
    }
    $log = Join-Path $build 'build.log'
    $ErrorActionPreference = 'Continue'
    & $make -f firmware/siv_demo/makefile "VERSION=$Version" all 2>&1 | ForEach-Object {
        $line = $_.ToString()
        Write-Host $line
        $line
    } | Set-Content -LiteralPath $log -Encoding UTF8
    $make_code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($make_code) { throw "SIV build failed with exit $make_code. See $log" }
    $warnings = @(Get-Content -LiteralPath $log | Where-Object { $_ -match ':\d+:\d+: warning:' })
    $own = @($warnings | Where-Object { $_ -match '[\\/]firmware[\\/]siv_demo[\\/]' }).Count
    Write-Host "Compiler warnings: our files=$own, SDK/generated=$($warnings.Count - $own)"
    if ($own) { throw 'Unexpected warnings in SIV sources.' }
    foreach ($name in @('siv_demo.out', 'siv_demo.map', 'toolbox/tool_settings.json',
                         'toolbox/primary_vendor_image.sign.bin', 'toolbox/programming_instructions_image.sign.bin',
                         'toolbox/programming_action_request.sign.bin', 'toolbox/debug_action_request.sign.bin')) {
        $file = Get-Item -LiteralPath (Join-Path $build $name)
        if (-not $file.Length) { throw "Empty artifact: $name" }
    }
    & python -B firmware/siv_demo/audit_build.py $build $Version
    if ($LASTEXITCODE) { throw 'SIV build audit failed.' }
    $code = 0
}
catch { Write-Host ('BUILD SIV error: ' + $_.Exception.Message) }
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
    Pop-Location
}
exit $code
