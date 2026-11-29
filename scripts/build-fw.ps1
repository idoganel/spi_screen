[CmdletBinding()]
param(
    [switch]$Clean,
    [switch]$Unsigned,
    [string[]]$MakeVariables = @(),
    [ValidateRange(1, 2147483647)][int]$Jobs,
    # Optional host encoder (e.g. build/host-mingw/assetpack.exe from check-mingw.ps1).
    [string]$AssetPack = ''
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
    if (-not $PSBoundParameters.ContainsKey('Jobs')) {
        if ($env:MAKE_JOBS) {
            if (-not [int]::TryParse($env:MAKE_JOBS, [ref]$Jobs) -or $Jobs -lt 1) {
                throw 'MAKE_JOBS must be a positive integer.'
            }
        } else {
            $Jobs = [Environment]::ProcessorCount
        }
    }
    # Also accept the documented single string of whitespace-separated assignments.
    $MakeVariables = @($MakeVariables | ForEach-Object { $_.Trim() -split '\s+(?=[A-Za-z_][A-Za-z0-9_]*=)' } | Where-Object { $_ })
    $settings = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    foreach ($variable in $MakeVariables) {
        if ($variable -cnotmatch '^([A-Za-z_][A-Za-z0-9_]*)=([^\r\n]+)$') {
            throw "Expected a make variable NAME=value: $variable"
        }
        $settings[$Matches[1]] = $Matches[2]
    }
    $lite_flag = if ($settings.ContainsKey('CC35_OTA_LITE')) { $settings['CC35_OTA_LITE'] } else { $env:CC35_OTA_LITE }
    $lite = $lite_flag -ceq '1'
    $build_parents = @($build_root)
    if ($lite) {
        $version = if ($settings.ContainsKey('VERSION')) { $settings['VERSION'] } elseif ($env:VERSION) { $env:VERSION } else { '0.1.0.0' }
        $variant = if ($settings.ContainsKey('OTA_LITE_VARIANT')) { $settings['OTA_LITE_VARIANT'] } elseif ($env:OTA_LITE_VARIANT) { $env:OTA_LITE_VARIANT } else { 'A' }
        if ($version -cnotmatch '^0(?:\.(?:0|[1-9][0-9]{0,9})){3}$' -or $variant -cnotin @('A', 'B')) {
            throw 'Invalid OTA lite version or variant.'
        }
        $lite_root = Join-Path $build_root 'ota-lite'
        $version_root = Join-Path $lite_root $version
        $build_parents += @($lite_root, $version_root)
        $fw_build = Join-Path $version_root $variant
    }
    # O1c: CC35_FLASH_MB=16 builds the full product for the 16 MB W25Q12PW into build/mb16/<VERSION>.
    $mb_flag = if ($settings.ContainsKey('CC35_FLASH_MB')) { $settings['CC35_FLASH_MB'] } else { $env:CC35_FLASH_MB }
    $mb16 = $mb_flag -ceq '16'
    $mb16_version = $null
    if ($mb16) {
        if ($lite) { throw 'CC35_FLASH_MB=16 is the full product; CC35_OTA_LITE=1 is the 4 MB lite image.' }
        $mb16_version = if ($settings.ContainsKey('VERSION')) { $settings['VERSION'] } elseif ($env:VERSION) { $env:VERSION } else { '0.3.0.0' }
        if ($mb16_version -cnotmatch '^0(?:\.(?:0|[1-9][0-9]{0,9})){3}$') { throw 'Invalid 16 MB version (major must be 0).' }
        $mb16_root = Join-Path $build_root 'mb16'
        $build_parents += @($mb16_root)
        $fw_build = Join-Path $mb16_root $mb16_version
    }
    foreach ($directory in ($build_parents + @($fw_build, (Join-Path $fw_build 'temp')))) {
        if (Test-Path -LiteralPath $directory) {
            $item = Get-Item -LiteralPath $directory -Force
            if (-not $item.PSIsContainer -or $item.LinkType) {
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
    # GMAKE=... given as a make variable also selects the make executable.
    $gmake_override = @($MakeVariables | Where-Object { $_ -match '^GMAKE=' } | Select-Object -First 1)
    if ($gmake_override) { $make = $gmake_override[0].Substring(6) }
    $make_args = @('-f', 'firmware/cc35xx/makefile', 'all') + $MakeVariables
    $make_args += "FW_UNSIGNED=$([int]$Unsigned.IsPresent)", "FW_MAKE_JOBS=$Jobs"
    $pack_override = @($MakeVariables | Where-Object { $_ -match '^ASSET_PACK=' })
    # P2 reserves persistent flash in both variants. Keep the short built-in
    # fallback; larger packs arrive over Wi-Fi/UART into PSRAM.
    $default_pack = 'assets-short.bin'
    if (-not $lite -and -not $pack_override -and -not $env:ASSET_PACK) {
        if (-not (Test-Path -LiteralPath (Join-Path $build_root $default_pack))) {
            $candidates = @('build/host/Release/assetpack.exe', 'build/host/Debug/assetpack.exe', 'build/host-mingw/assetpack.exe')
            if ($AssetPack) { $candidates = @($AssetPack) }
            $encoder = $candidates |
                Where-Object { Test-Path -LiteralPath (Join-Path $repo_root $_) } | Select-Object -First 1
            if (-not $encoder) { throw 'Missing host assetpack.exe; run scripts/check.ps1 or scripts/check-mingw.ps1 first.' }
            [string[]]$short = @('--short')
            & python -B tools/assetpack.py testpack "build/$default_pack" --exe $encoder @short
            if ($LASTEXITCODE -ne 0) { throw 'Default asset testpack generation failed (local ffmpeg required).' }
        }
        $make_args += @("ASSET_PACK=build/$default_pack")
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
    $objects = Get-Content -LiteralPath (Join-Path $fw_build 'objects.txt')
    $warnings = @($objects | ForEach-Object {
        Get-Content -LiteralPath "$_.diag" | Where-Object { $_ -match ':\d+:\d+: warning:' }
    })
    $own_warnings = @($warnings | Where-Object { ('/' + $_) -match '[\\/]firmware[\\/]|[\\/]platform[\\/](cc35xx|common)[\\/]|[\\/]common[\\/]|[\\/]ui[\\/]|[\\/]assets[\\/]|[\\/]config[\\/]' }).Count
    Write-Host "Compiler warnings: our files=$own_warnings, generated/SDK=$($warnings.Count - $own_warnings)"
    $artifacts = @('spi_screen.out', 'spi_screen.map')
    if (-not $Unsigned) {
        $artifacts += @('toolbox/primary_vendor_image.sign.bin',
                            'toolbox/programming_instructions_image.sign.bin',
                            'toolbox/programming_action_request.sign.bin',
                            'toolbox/debug_action_request.sign.bin', 'toolbox/tool_settings.json')
    }
    foreach ($artifact in $artifacts) {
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
    $erase_audio = if ($settings.ContainsKey('CC35_ERASE_AUDIO')) { $settings['CC35_ERASE_AUDIO'] } else { $env:CC35_ERASE_AUDIO }
    $erase_audit = @('--erase-audio', $(if ($erase_audio) { $erase_audio } else { '0' }))
    if ($Unsigned) {
        $audit_args = @('--psram-only', (Join-Path $fw_build 'spi_screen.map')) + $erase_audit
        if ($lite) { $audit_args += '--lite' }
        & python -B tools/fw_audit.py @audit_args
        Write-Host 'Unsigned link complete. Signed bundle audit requires a signed build.'
    } elseif ($lite) {
        $audit_args = @($fw_build, $version, $variant)
        $siv = if ($settings.ContainsKey('CC35_SIV_OTA')) { $settings['CC35_SIV_OTA'] } else { $env:CC35_SIV_OTA }
        if ($siv -ceq '1') { $audit_args += '--siv' }
        & python -B tools/ota_lite_audit.py @audit_args
    } elseif ($mb16) {
        & python -B tools/fw_audit.py --mb16 $fw_build $mb16_version @erase_audit
    } else {
        & python -B tools/fw_audit.py @erase_audit
    }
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
