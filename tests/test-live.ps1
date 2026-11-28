param([string]$Exe, [string]$OutputDir)
# FS1: the live fan screen in the simulator. A simulated fan follows the commanded duty with a
# 1.5 s lag towards duty * 49 RPM; the screen shows that RPM and animates nothing else.
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null

function Test-Bmp([string]$Path) {
    [byte[]]$bmp = [IO.File]::ReadAllBytes($Path)
    if ($bmp.Length -ne 172854 -or $bmp[0] -ne 66 -or $bmp[1] -ne 77 -or
        [BitConverter]::ToInt32($bmp, 18) -ne 240 -or [BitConverter]::ToInt32($bmp, 22) -ne 240 -or
        [BitConverter]::ToInt16($bmp, 28) -ne 24) { throw "Invalid 240x240 BMP: $Path" }
    $varied = $false
    for ($i = 57; $i -lt $bmp.Length; $i += 3) {
        if ($bmp[$i] -ne $bmp[54] -or $bmp[$i+1] -ne $bmp[55] -or $bmp[$i+2] -ne $bmp[56]) { $varied = $true; break }
    }
    if (-not $varied) { throw "Uniform image: $Path" }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

# One dump; returns the BMP hash and the live state. Both pixel orders must give the same picture.
function Invoke-Live([uint32]$Time, [string]$Name, [string]$Script) {
    $hash = $null
    $state = $null
    foreach ($format in @('rgb565', 'rgb565s')) {
        $path = Join-Path $OutputDir "$Name-$format.bmp"
        $arguments = @('--dump', $Time, $path, '--scene', 'fan', '--demo', 'live', '--format', $format, '--print-state')
        if ($Script) { $arguments += @('--input', $Script) }
        $out = (& $Exe @arguments) -join "`n"
        if ($LASTEXITCODE -ne 0) { throw "Dump failed: $Name $format" }
        $h = Test-Bmp $path
        if ($hash -and $hash -ne $h) { throw "Byte-order mismatch: $Name" }
        $hash = $h
        $state = $out
    }
    if ($state -notmatch 'demo=live' -or $state -notmatch 'LIVE rpm=(\d+) duty=(\d+)') { throw "No live state: $state" }
    return [pscustomobject]@{ Hash = $hash; Rpm = [int]$Matches[1]; Duty = [int]$Matches[2]; State = $state }
}

# A stopped fan: nothing changes on the screen by itself (no sweep, no fake temperature).
$idle0 = Invoke-Live 0 'idle0' ''
$idle6 = Invoke-Live 6000 'idle6' ''
if ($idle0.Rpm -ne 0 -or $idle6.Rpm -ne 0 -or $idle6.Duty -ne 0) { throw "Idle fan not at zero: $($idle6.State)" }
if ($idle0.Hash -ne $idle6.Hash) { throw 'The live screen animated with the fan stopped.' }

# Command 50 % through the same path as the knob. The fan follows with the lag.
$samples = @()
foreach ($time in @(0, 1500, 3000, 6000, 12000)) {
    $samples += Invoke-Live $time "p50-$time" '+50'
}
if ($samples[0].Rpm -ne 0 -or $samples[0].Duty -ne 50) { throw "Command not applied at once: $($samples[0].State)" }
if ($samples[0].State -notmatch 'STATE speed=50 ') { throw "Control state wrong: $($samples[0].State)" }
for ($i = 1; $i -lt $samples.Count; ++$i) {
    if ($samples[$i].Rpm -le $samples[$i - 1].Rpm) { throw "RPM did not rise: $($samples[$i - 1].Rpm) -> $($samples[$i].Rpm)" }
    if ($samples[$i].Duty -ne 50) { throw 'Duty changed without a command.' }
}
# One time constant gives 63 % of 2,450 (1,549). The feed runs at 4 Hz, so it may trail by up to 250 ms.
if ($samples[1].Rpm -lt 1250 -or $samples[1].Rpm -gt 1560) { throw "RPM at 1.5 s out of range: $($samples[1].Rpm)" }
if ($samples[3].Rpm -lt 2350 -or $samples[3].Rpm -gt 2450) { throw "RPM at 6 s out of range: $($samples[3].Rpm)" }
if ($samples[4].Rpm -lt 2430 -or $samples[4].Rpm -gt 2450) { throw "RPM did not settle near 2450: $($samples[4].Rpm)" }
$hashes = @($samples | ForEach-Object { $_.Hash } | Select-Object -Unique)
if ($hashes.Count -ne $samples.Count) { throw 'The picture did not change with the RPM.' }
$again = Invoke-Live 6000 'p50-6000-repeat' '+50'
if ($again.Hash -ne $samples[3].Hash -or $again.Rpm -ne $samples[3].Rpm) { throw 'Live dump is not deterministic.' }

# Full speed settles at 4,900 RPM; the four-digit number is in the dump for a visual check.
$full = Invoke-Live 12000 'p100' '+100'
if ($full.Rpm -lt 4850 -or $full.Rpm -gt 4900 -or $full.Duty -ne 100) { throw "Full speed: $($full.State)" }

# Mode and heat stay user state with no effect on the fan.
$ui = Invoke-Live 3000 'mode-heat' 'click,+2,click,+1'
if ($ui.Rpm -ne 0 -or $ui.Duty -ne 0 -or $ui.State -notmatch 'mode=2 heat=1') { throw "Mode/heat reached the fan: $($ui.State)" }

# Arguments and the benchmark path accept the new profile; bad names are still refused.
$previous = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $Exe --dump 0 (Join-Path $OutputDir 'bad.bmp') --scene fan --demo bogus 2>&1 | Out-Null
$code = $LASTEXITCODE
$ErrorActionPreference = $previous
if ($code -eq 0) { throw 'Invalid --demo accepted.' }
$o = (& $Exe --bench 60 --scene fan --demo live) -join "`n"
if ($LASTEXITCODE -ne 0 -or $o -notmatch 'demo=live') { throw "Live bench failed: $o" }
Write-Host "PASS live: idle stays still, 50% -> $($samples[4].Rpm) RPM with lag, full speed $($full.Rpm) RPM, mode/heat isolated, deterministic, both byte orders"
