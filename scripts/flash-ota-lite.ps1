[CmdletBinding()]
param(
    [ValidatePattern('^0(?:\.(?:0|[1-9][0-9]{0,9})){3}$')]
    [string]$Version = '0.1.0.0',
    [ValidateSet('A', 'B')][string]$Variant = 'A',
    [ValidatePattern('^[A-Za-z0-9]+$')][string]$Serial = 'LS4205DO',
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$lite = Join-Path $repo 'build/ota-lite'
$directory = Join-Path $lite "$Version/$($Variant.ToUpperInvariant())"
$temp = Join-Path $directory 'temp'
$fw = Join-Path $repo 'build/fw'
$toolbox = Join-Path $fw 'toolbox-runtime'
$exe = Join-Path $toolbox 'simplelink-wifi-toolbox.exe'
$settings = Join-Path $directory 'toolbox/tool_settings.json'
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP

function Show-Command([string[]]$Arguments) {
    $quoted = @($exe) + $Arguments | ForEach-Object { "'" + $_.Replace("'", "''") + "'" }
    Write-Host ('& ' + ($quoted -join ' '))
}

Push-Location $repo
try {
    foreach ($path in @((Join-Path $repo 'build'), $lite, (Join-Path $lite $Version), $directory, $temp,
                       (Join-Path $directory 'toolbox'), $fw, $toolbox)) {
        $item = Get-Item -LiteralPath $path -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Build path must be a regular directory: $path"
        }
    }
    & python -B tools/ota_lite_audit.py $directory $Version $Variant.ToUpperInvariant() --verify-only
    if ($LASTEXITCODE -ne 0) { throw 'Lite bundle failed its audit.' }
    $tool = Get-Item -LiteralPath $exe
    if ($tool.PSIsContainer -or ($tool.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Toolbox executable must be a regular file: $exe"
    }
    $device = @('programmer', '-i', 'XDS110', '-param1', $Serial)
    $erase = @('--temp_dir', $temp) + $device + @('full_flash_erase', '--flash_type', 'IS25WJ032F',
        '--enable_ota', '--activation_type', 'sdk_example_key', '--psram_type', 'STACKED_PSRAM_AP_8M')
    $program = $device + @('programming', '--tool_settings', $settings)
    Write-Host 'Before the first flash after any layout change, run this erase command separately.'
    Show-Command $erase
    Write-Host 'Program the lite image.'
    if ($DryRun) {
        Show-Command (@('--temp_dir', $temp) + $program)
        Get-Content -LiteralPath $settings
        exit 0
    }
    $run_temp = Join-Path $temp ('flash-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $run_temp | Out-Null
    $env:TEMP = $run_temp
    $env:TMP = $run_temp
    $program = @('--temp_dir', $run_temp) + $program
    Show-Command $program
    Push-Location $toolbox
    try {
        & $exe @program
        if ($LASTEXITCODE -ne 0) { throw "Toolbox exited with code $LASTEXITCODE." }
    }
    finally { Pop-Location }
    $logs = @(Get-ChildItem -LiteralPath (Join-Path $run_temp 'logs') -Filter '*_swt.log' -File)
    if (-not $logs -or ($logs | Select-String -Pattern ' - ERROR : |Timeout occur' -List)) {
        throw "Toolbox did not report a clean programming run. See $run_temp"
    }
    exit 0
}
catch {
    Write-Host ('FLASH OTA LITE error: ' + $_.Exception.Message)
    exit 1
}
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
    Pop-Location
}
