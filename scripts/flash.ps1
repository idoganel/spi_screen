# A plain parameter block keeps -Debug as the requested operation switch,
# rather than PowerShell's unrelated common diagnostic parameter.
param(
    [ValidatePattern('^[A-Za-z0-9]+$')]
    [string]$Serial = 'LS4205DO',
    [switch]$DryRun,
    [switch]$Debug
)
$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent $PSScriptRoot
$fw_build = Join-Path $repo_root 'build/fw'
$toolbox = Join-Path $fw_build 'toolbox-runtime'
$executable = Join-Path $toolbox 'simplelink-wifi-toolbox.exe'
$settings = Join-Path $fw_build 'toolbox/tool_settings.json'
$subcommand = if ($Debug) { 'programming_and_debug' } else { 'programming' }
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP

try {
    # Do not accept a general-purpose programmer command or extra CLI arguments.
    $allowed = @('programming', 'programming_and_debug')
    if ($subcommand -notin $allowed -or $args.Count -ne 0) {
        throw 'Only programming and programming_and_debug are allowed.'
    }
    foreach ($file in @($executable, $settings)) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
            throw "Missing $file; run scripts/build-fw.ps1 first."
        }
    }
    $arguments = @('programmer', '-i', 'XDS110', '-param1', $Serial, $subcommand,
                   '--tool_settings', $settings)
    if ($Debug) {
        $tdb = Join-Path $toolbox 'programmer/binaries/bl2/ti_debug.CC35XXE.sign.bin'
        if (-not (Test-Path -LiteralPath $tdb -PathType Leaf)) { throw "Missing TDB: $tdb" }
        $arguments += @('--path_to_tdb', $tdb)
    }
    $quoted = @($executable) + $arguments | ForEach-Object { "'" + $_.Replace("'", "''") + "'" }
    Write-Host ('& ' + ($quoted -join ' '))
    if ($DryRun) { exit 0 }

    # The frozen Toolbox runtime also extracts files into TEMP/TMP.
    $temp = Join-Path $fw_build 'temp'
    foreach ($directory in @((Join-Path $repo_root 'build'), $fw_build, $toolbox, $temp)) {
        $item = Get-Item -LiteralPath $directory -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Programmer directory must be regular: $directory"
        }
    }
    $env:TEMP = $temp
    $env:TMP = $temp

    $log_directory = Join-Path $toolbox 'logs'
    $previous_logs = @{}
    if (Test-Path -LiteralPath $log_directory) {
        foreach ($file in Get-ChildItem -LiteralPath $log_directory -File) {
            $previous_logs[$file.FullName] = [IO.File]::ReadAllBytes($file.FullName)
        }
    }
    Push-Location $fw_build
    try {
        & $executable @arguments
        $code = $LASTEXITCODE
    }
    finally { Pop-Location }
    $newest_log = Get-ChildItem -LiteralPath $log_directory -File |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not $newest_log) { throw 'Toolbox produced no runtime log.' }
    $contents = [IO.File]::ReadAllBytes($newest_log.FullName)
    $offset = 0
    if ($previous_logs.ContainsKey($newest_log.FullName)) {
        $previous = $previous_logs[$newest_log.FullName]
        # Appended logs retain their entire old prefix; rotated/truncated logs
        # are new content even when Toolbox reuses the same filename.
        if ($contents.Length -ge $previous.Length) {
            $same_prefix = $true
            for ($i = 0; $i -lt $previous.Length; $i++) {
                if ($contents[$i] -ne $previous[$i]) { $same_prefix = $false; break }
            }
            if ($same_prefix) { $offset = $previous.Length }
        }
    }
    if ($contents.Length -eq $offset) { throw 'Toolbox wrote no new log content.' }
    $run_lines = [Text.Encoding]::UTF8.GetString($contents, $offset, $contents.Length - $offset) -split '\r?\n'
    $failures = @($run_lines | Where-Object { $_ -match ' - ERROR : |Timeout occur' })
    $failures | ForEach-Object { Write-Host $_ }
    if ($failures.Count -gt 0) { throw "Toolbox log reports failure: $($newest_log.FullName)" }
    if ($Debug) {
        $debug_success = @($run_lines | Where-Object { $_ -match 'Successfully start debug mode' })
        if ($debug_success.Count -eq 0) {
            throw "Toolbox log lacks 'Successfully start debug mode': $($newest_log.FullName)"
        }
        $debug_success | ForEach-Object { Write-Host $_ }
    }
    exit $code
}
catch {
    Write-Host ('FLASH error: ' + $_.Exception.Message)
    exit 1
}
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
}
