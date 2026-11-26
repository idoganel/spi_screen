param([string]$Exe, [string]$OutputDir)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
function Run-Sim([string[]]$Arguments) {
    $out = & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "spi_sim failed: $Arguments" }
    return ($out -join "`n")
}
function Test-Bmp([string]$Path) {
    [byte[]]$bmp = [IO.File]::ReadAllBytes($Path)
    if ($bmp.Length -ne 172854 -or $bmp[0] -ne 66 -or $bmp[1] -ne 77) { throw "Invalid BMP: $Path" }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}
$hash = @{}
foreach ($state in @('watch', 'fan', 'video')) {
    $first = $null
    foreach ($format in @('rgb565', 'rgb565s')) {
        $path = Join-Path $OutputDir "$state-$format.bmp"
        Run-Sim @('--dump', '500', $path, '--scene', 'app', '--state', $state, '--time', '03:15:30', '--format', $format) | Out-Null
        $h = Test-Bmp $path
        if ($first -and $first -ne $h) { throw "Format mismatch in $state" }
        $first = $h
    }
    $hash[$state] = $first
}
if (@($hash.Values | Select-Object -Unique).Count -ne 3) { throw 'The three states look identical.' }
# Scripted walk: every transition, hook order and idle return, driven with explicit times.
$script = '100@NAV:S,500@NAV:S,1000@FUNC:S,2000@END,2500@FUNC:S,3000@FUNC:L,3500@NAV:L,4000@FUNC:L,5000@NAV:S,6000@NAV:L'
$out = Run-Sim @('--dump', '7000', (Join-Path $OutputDir 'walk.bmp'), '--scene', 'app', '--script', $script, '--print-state')
foreach ($expected in @('power_profile(1)', 'fan_set_speed(33)', 'video_start', 'video_stop', 'melody_set(1)',
    'melody_set(0)', 'power_profile(0)', 'APP state=watch')) {
    if ($out -notmatch [regex]::Escape($expected)) { throw "Walk output misses '$expected':`n$out" }
}
# 15 s idle in FAN returns to WATCH on its own.
$out = Run-Sim @('--dump', '16000', (Join-Path $OutputDir 'idle.bmp'), '--scene', 'app', '--script', '100@NAV:S', '--print-state')
if ($out -notmatch 'APP state=watch') { throw "Idle return failed: $out" }
$out = Run-Sim @('--dump', '14000', (Join-Path $OutputDir 'idle2.bmp'), '--scene', 'app', '--script', '100@NAV:S', '--print-state')
if ($out -notmatch 'APP state=fan') { throw "Left FAN too early: $out" }
foreach ($arguments in @(@('--dump', '0', 'x.bmp', '--scene', 'app', '--script', 'bogus'),
    @('--dump', '0', 'x.bmp', '--scene', 'app', '--script', '100@NAV:X'),
    @('--dump', '0', 'x.bmp', '--scene', 'app', '--script', '200@NAV:S,100@NAV:S'),
    @('--dump', '0', 'x.bmp', '--scene', 'app', '--time', '25:00:00'),
    @('--dump', '0', 'x.bmp', '--scene', 'app', '--state', 'bad'),
    @('--dump', '0', 'x.bmp', '--scene', 'fan', '--state', 'fan'))) {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $Exe @arguments 2>&1 | Out-Null
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    if ($code -eq 0) { throw "Invalid arguments accepted: $arguments" }
}
foreach ($state in @('watch', 'fan', 'video')) {
    $o = Run-Sim @('--bench', '60', '--scene', 'app', '--state', $state)
    if ($o -notmatch 'scene=app') { throw "Bad app bench: $o" }
    Write-Host $o
}
Write-Host 'PASS app scene: dumps per state, scripted transitions, idle return, argument validation, bench'
