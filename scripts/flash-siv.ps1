param(
    [ValidatePattern('^(0|[1-9][0-9]{0,9})(\.(0|[1-9][0-9]{0,9})){3}$')]
    [string]$Version = '1.0.0.0',
    [ValidatePattern('^[A-Za-z0-9]+$')]
    [string]$Serial = 'LS4205DO',
    [switch]$DryRun,
    [switch]$Debug
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo "build/siv/$Version"
$runtime = Join-Path $repo 'build/fw/toolbox-runtime'
$executable = Join-Path $runtime 'simplelink-wifi-toolbox.exe'
$settings = Join-Path $build 'toolbox/tool_settings.json'
$temp = Join-Path $build 'temp'
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP

try {
    if ($args.Count) { throw 'Only programming and programming_and_debug are allowed.' }
    foreach ($directory in @('build', 'build/siv', "build/siv/$Version", "build/siv/$Version/toolbox",
                             "build/siv/$Version/syscfg", "build/siv/$Version/temp", 'build/fw',
                             'build/fw/toolbox-runtime')) {
        $item = Get-Item -LiteralPath (Join-Path $repo $directory) -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Expected a regular workspace directory: $directory"
        }
    }
    foreach ($path in @($executable, $settings, (Join-Path $build 'memory.json'))) {
        $item = Get-Item -LiteralPath $path -Force
        if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Expected an artifact from scripts/build-siv.ps1: $path"
        }
    }
    $action = Get-Content -LiteralPath (Join-Path $build 'syscfg/action_request_extra.txt')
    $safe = @('activation_type=sdk_example_key', 'fuse_programming_instruction_update=false',
              'flash_factory_reset=false', 'protected_storage=false', 'tbl_image_rollback_enabled=false',
              'wsoc_image_rollback_enabled=false', 'vendor_image_rollback_enabled=false',
              'vendor_bl3_rollback_enabled=false')
    foreach ($entry in $safe) {
        if ($entry -cnotin $action) { throw "Unsafe ActionReq setting: $entry is missing" }
    }
    $subcommand = if ($Debug) { 'programming_and_debug' } else { 'programming' }
    $arguments = @('programmer', '-i', 'XDS110', '-param1', $Serial, $subcommand, '--tool_settings', $settings)
    if ($Debug) {
        $tdb = Join-Path $runtime 'programmer/binaries/bl2/ti_debug.CC35XXE.sign.bin'
        if (-not (Test-Path -LiteralPath $tdb -PathType Leaf)) { throw "Missing TDB: $tdb" }
        $arguments += @('--path_to_tdb', $tdb)
    }
    $quoted = @($executable) + $arguments | ForEach-Object { "'" + $_.Replace("'", "''") + "'" }
    Write-Host ('& ' + ($quoted -join ' '))
    if ($DryRun) { exit 0 }

    # This step replaces the normal flash map. The runtime writes its own log.
    $env:TEMP = $temp
    $env:TMP = $temp
    $logs = Join-Path $runtime 'logs'
    $before = @{}
    if (Test-Path -LiteralPath $logs) {
        foreach ($file in Get-ChildItem -LiteralPath $logs -File) {
            $before[$file.FullName] = Get-Content -LiteralPath $file.FullName -Raw
        }
    }
    Push-Location $build
    try {
        & $executable @arguments
        $code = $LASTEXITCODE
    }
    finally { Pop-Location }
    $latest = Get-ChildItem -LiteralPath $logs -File | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not $latest) { throw 'Toolbox produced no runtime log.' }
    $tail = Get-Content -LiteralPath $latest.FullName -Raw
    $prefix = $before[$latest.FullName]
    if ($prefix -and $tail.StartsWith($prefix, [StringComparison]::Ordinal)) {
        $tail = $tail.Substring($prefix.Length)
    }
    if (-not $tail -or $tail -match ' - ERROR : |Timeout occur' -or
        ($Debug -and $tail -notmatch 'Successfully start debug mode')) {
        throw "Toolbox log lacks successful completion: $($latest.FullName)"
    }
    exit $code
}
catch {
    Write-Host ('FLASH SIV error: ' + $_.Exception.Message)
    exit 1
}
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
}
