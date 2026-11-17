param([string]$Exe, [int]$ProfilerEnabled = 0)
$ErrorActionPreference = 'Stop'
$default_output = & $Exe --bench 30 --scene full
if ($LASTEXITCODE -ne 0 -or $default_output -notmatch 'band_rows=34 ' -or
    $default_output -notmatch 'bands=240 ' -or $default_output -notmatch 'bytes=3456000 ') {
    throw "Wrong default F2 band size: $default_output"
}
foreach ($scene in @('fan', 'full')) {
    foreach ($format in @('rgb565', 'rgb565s')) {
        foreach ($rows in @(7, 20, 34)) {
            $output = & $Exe --bench 30 --scene $scene --format $format --band-rows $rows
            if ($LASTEXITCODE -ne 0) { throw "Bench failed: $scene $format $rows" }
            Write-Host $output
            if ($output -notmatch 'bands=(\d+) .*bytes=(\d+)') { throw 'Missing bench counters.' }
            $bands = [long]$Matches[1]
            $bytes = [long]$Matches[2]
            if ($bands -le 0 -or $bytes -le 0 -or $bytes -gt ($bands * 240 * $rows * 2)) {
                throw 'Inconsistent flush payload/buffer size.'
            }
            if ($scene -eq 'full' -and ($bands -ne (30 * [Math]::Ceiling(240.0 / $rows)) -or $bytes -ne (30 * 115200))) {
                throw "Wrong full-screen band/byte count: $output"
            }
        }
    }
}
foreach ($arguments in @(@('--bench', '0'), @('--bench', '30', '--band-rows', '0'),
    @('--bench', '1', '--format', 'bad'), @('--dump', '-1', 'unused.bmp'),
    @('--bench', '1', '--scene', 'bad'), @('--dump', '1'),
    @('--prof', '0'), @('--prof', '2', '--demo', 'bad'), @('--bench', '2', '--demo', 'bad'))) {
    # The expected stderr is usage text; exit status is the assertion here.
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $Exe @arguments 2>&1 | Out-Null
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    if ($code -eq 0) { throw "Invalid arguments accepted: $arguments" }
}
Write-Host 'PASS bench counters and argument validation'
if ($ProfilerEnabled) {
    $profile = (& $Exe --prof 120 --scene fan --demo realistic) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $profile -notmatch 'PROF frames=120 overflow=0 mismatches=0' -or
        $profile -notmatch 'execute_drawing') { throw "Bad profiler capture: $profile" }
} else {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $Exe --prof 1 2>&1 | Out-Null
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    if ($code -ne 2) { throw 'Disabled profiler must reject capture.' }
}
