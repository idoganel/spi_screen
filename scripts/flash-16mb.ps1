[CmdletBinding()]
param(
    [ValidatePattern('^0(?:\.(?:0|[1-9][0-9]{0,9})){3}$')]
    [string]$Version = '0.3.0.0',
    [ValidatePattern('^[A-Za-z0-9]+$')][string]$Serial = 'LS4205DO',
    # Prints the Toolbox invocations without running them.
    [switch]$DryRun
)
# First flash of the 16 MB W25Q12PW layout (CC35_FLASH_MB=16). Mirrors flash-ota-lite.ps1: only the
# staged Toolbox under build/fw/toolbox-runtime runs, never the installed one under C:/ti.
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$directory = Join-Path $repo "build/mb16/$Version"
$temp = Join-Path $directory 'temp'
$toolbox = Join-Path $repo 'build/fw/toolbox-runtime'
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
    foreach ($path in @((Join-Path $repo 'build'), (Join-Path $repo 'build/mb16'), $directory, $temp,
                       (Join-Path $directory 'toolbox'), (Join-Path $repo 'build/fw'), $toolbox)) {
        $item = Get-Item -LiteralPath $path -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Build path must be a regular directory: $path"
        }
    }
    & python -B tools/fw_audit.py --mb16 $directory $Version --verify-only
    if ($LASTEXITCODE -ne 0) { throw '16 MB bundle failed its audit.' }
    $tool = Get-Item -LiteralPath $exe
    if ($tool.PSIsContainer -or ($tool.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Toolbox executable must be a regular file: $exe"
    }
    $device = @('programmer', '-i', 'XDS110', '-param1', $Serial)
    # Read-only probe: expect W25Q12PW before anything is erased.
    $detect = @('--temp_dir', $temp) + $device + @('detect_flash_type')
    $erase = @('--temp_dir', $temp) + $device + @('full_flash_erase', '--flash_type', 'W25Q12PW',
        '--enable_ota', '--activation_type', 'sdk_example_key', '--psram_type', 'STACKED_PSRAM_AP_8M')
    # The programmer waits --erase_timeout seconds for the TI bootloader to clear the larger map (default 110).
    $program = $device + @('programming', '--tool_settings', $settings, '--erase_timeout', '300')
    Write-Host '1. Read-only: confirm the programmer sees the 16 MB W25Q12PW.'
    Show-Command $detect
    Write-Host '2. Before the first flash after any layout change, erase (separately, UART terminal closed).'
    Show-Command $erase
    Write-Host '3. Program the 16 MB image.'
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
    Write-Host ('FLASH 16MB error: ' + $_.Exception.Message)
    exit 1
}
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
    Pop-Location
}
