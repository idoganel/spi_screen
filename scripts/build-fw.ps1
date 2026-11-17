[CmdletBinding()]
param(
    [switch]$Clean,
    [string[]]$MakeVariables = @()
)
$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent $PSScriptRoot
$build_root = Join-Path $repo_root 'build'
$fw_build = Join-Path $build_root 'fw'
$exit_code = 1
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP

Push-Location $repo_root
try {
    foreach ($directory in @($build_root, $fw_build)) {
        if (Test-Path -LiteralPath $directory) {
            $item = Get-Item -LiteralPath $directory -Force
            if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Build directory must be a regular directory: $directory"
            }
            $resolved = (Resolve-Path -LiteralPath $directory).Path
            if (-not $resolved.StartsWith($repo_root + '\', [StringComparison]::OrdinalIgnoreCase)) {
                throw "Build directory escapes the workspace: $resolved"
            }
        }
    }
    if ($Clean -and (Test-Path -LiteralPath $fw_build)) {
        Remove-Item -LiteralPath $fw_build -Recurse -Force
    }
    New-Item -ItemType Directory -Path (Join-Path $fw_build 'temp') -Force | Out-Null
    $env:TEMP = Join-Path $fw_build 'temp'
    $env:TMP = $env:TEMP
    $make = $env:GMAKE
    if (-not $make) {
        $default = Get-Content -LiteralPath (Join-Path $repo_root 'firmware/cc35xx/paths.mk') |
            Where-Object { $_ -match '^GMAKE\s+\?=\s+(.+)$' }
        $make = ($default -replace '^GMAKE\s+\?=\s+', '').Trim()
    }
    # Also accept the documented single string of whitespace-separated assignments.
    $MakeVariables = @($MakeVariables | ForEach-Object { $_ -split '\s+' } | Where-Object { $_ })
    foreach ($variable in $MakeVariables) {
        if ($variable -notmatch '^[A-Za-z_][A-Za-z0-9_]*=[^\r\n]+$') {
            throw "Expected a make variable NAME=value: $variable"
        }
    }
    $make_args = @('-f', 'firmware/cc35xx/makefile', 'all') + $MakeVariables
    $pack_override = @($MakeVariables | Where-Object { $_ -match '^ASSET_PACK=' })
    # The Wi-Fi image leaves ~36 KB of app slot with the full 1.46 MB pack, and
    # video now arrives over Wi-Fi, so it embeds the short test pack (0.2 s/clip).
    $wifi_off = @($MakeVariables | Where-Object { $_ -match '(^|\s)CC35_WIFI=0(\s|$)' })
    $default_pack = if ($wifi_off) { 'assets-test.bin' } else { 'assets-short.bin' }
    if (-not $pack_override -and -not $env:ASSET_PACK) {
        if (-not (Test-Path -LiteralPath (Join-Path $build_root $default_pack))) {
            $encoder = @('build/host/Release/assetpack.exe', 'build/host/Debug/assetpack.exe') |
                Where-Object { Test-Path -LiteralPath (Join-Path $repo_root $_) } | Select-Object -First 1
            if (-not $encoder) { throw 'Missing host assetpack.exe; run scripts/check.ps1 first.' }
            [string[]]$short = @()
            if (-not $wifi_off) { $short = @('--short') }
            & python -B tools/assetpack.py testpack "build/$default_pack" --exe $encoder @short
            if ($LASTEXITCODE -ne 0) { throw 'Default asset testpack generation failed (local ffmpeg required).' }
        }
        $make_args += @("ASSET_PACK=$($repo_root -replace '\\', '/')/build/$default_pack")
    }
    $log = Join-Path $fw_build 'build.log'
    # Native stderr contains compiler diagnostics; only the exit code decides failure.
    $ErrorActionPreference = 'Continue'
    & $make @make_args 2>&1 | ForEach-Object {
        $line = $_.ToString()
        Write-Host $line
        $line
    } | Set-Content -LiteralPath $log -Encoding UTF8
    $make_exit = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($make_exit -ne 0) {
        throw "Firmware build failed (make exit $make_exit). See $log"
    }
    $warnings = @(Get-Content -LiteralPath $log | Where-Object { $_ -match ':\d+:\d+: warning:' })
    $own_warnings = @($warnings | Where-Object { $_ -match '[\\/]firmware[\\/]|[\\/]platform[\\/](cc35xx|common)[\\/]|[\\/]common[\\/]|[\\/]ui[\\/]|[\\/]assets[\\/]|[\\/]config[\\/]' }).Count
    Write-Host "Compiler warnings: our files=$own_warnings, generated/SDK=$($warnings.Count - $own_warnings)"
    foreach ($artifact in @('spi_screen.out', 'spi_screen.map', 'toolbox/primary_vendor_image.sign.bin',
                            'toolbox/programming_instructions_image.sign.bin',
                            'toolbox/programming_action_request.sign.bin',
                            'toolbox/debug_action_request.sign.bin', 'toolbox/tool_settings.json')) {
        $file = Get-Item -LiteralPath (Join-Path $fw_build $artifact)
        if ($file.Length -eq 0) { throw "Empty artifact: $artifact" }
        Write-Host ("{0}: {1} bytes" -f $file.FullName, $file.Length)
    }
    $map = Get-Content -LiteralPath (Join-Path $fw_build 'spi_screen.map')
    $memory_start = [Array]::IndexOf($map, 'MEMORY CONFIGURATION')
    $memory_end = [Array]::IndexOf($map, 'SEGMENT ALLOCATION MAP')
    if ($memory_start -ge 0 -and $memory_end -gt $memory_start) {
        $map[$memory_start..($memory_end - 1)] | ForEach-Object { Write-Host $_ }
    }
    if ($own_warnings -ne 0) { throw 'Warnings in project firmware sources.' }
    & python -B tools/fw_audit.py
    if ($LASTEXITCODE -ne 0) { throw 'Firmware placement audit failed.' }
    $exit_code = 0
}
catch {
    Write-Host ('BUILD-FW error: ' + $_.Exception.Message)
}
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
    Pop-Location
}
exit $exit_code
