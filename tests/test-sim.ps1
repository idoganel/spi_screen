param([string]$Exe, [string]$OutputDir, [ValidateSet('fan', 'full')][string]$Scene,
    [ValidateSet('sweep', 'realistic')][string]$Demo = 'sweep')
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
$time_hashes = @()
foreach ($time in @(0, 1234, 4800)) {
    $hashes = @()
    foreach ($suffix in @('rgb565', 'rgb565s', 'repeat')) {
        $format = if ($suffix -eq 'repeat') { 'rgb565' } else { $suffix }
        $path = Join-Path $OutputDir "$time-$suffix.bmp"
        & $Exe --dump $time $path --scene $Scene --format $format --demo $Demo
        if ($LASTEXITCODE -ne 0) { throw "Dump failed: $Scene $time $format" }
        [byte[]]$bmp = [IO.File]::ReadAllBytes($path)
        if ($bmp.Length -ne 172854 -or $bmp[0] -ne 66 -or $bmp[1] -ne 77 -or
            [BitConverter]::ToInt32($bmp, 18) -ne 240 -or [BitConverter]::ToInt32($bmp, 22) -ne 240 -or
            [BitConverter]::ToInt16($bmp, 28) -ne 24) { throw "Invalid 240x240 BMP: $path" }
        $varied = $false
        for ($i = 57; $i -lt $bmp.Length; $i += 3) {
            if ($bmp[$i] -ne $bmp[54] -or $bmp[$i+1] -ne $bmp[55] -or $bmp[$i+2] -ne $bmp[56]) {
                $varied = $true
                break
            }
        }
        if (-not $varied) { throw "Uniform image: $path" }
        $hashes += (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    }
    if ($hashes[0] -ne $hashes[1] -or $hashes[0] -ne $hashes[2]) {
        throw "Determinism/byte-order mismatch: $Scene at $time ms"
    }
    $time_hashes += $hashes[0]
}
if (($time_hashes | Select-Object -Unique).Count -ne 3) { throw 'Scene did not animate.' }
Write-Host "PASS ${Scene}: dimensions, nonuniform, animation, determinism, RGB565 equivalence at three times"
