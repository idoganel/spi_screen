param([string]$Exe, [string]$OutputDir)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
$expected = 'STATE speed=10 mode=3 heat=2 focus=speed demo=off'
foreach ($format in @('rgb565', 'rgb565s')) {
    foreach ($repeat in @(1, 2)) {
        $path = Join-Path $OutputDir "$format-$repeat.bmp"
        $output = & $Exe --dump 1234 $path --demo sweep --format $format --input '+5,+5,click,-1,click,+2,click' --print-state
        if ($LASTEXITCODE -ne 0 -or $output -ne $expected) { throw "Unexpected input state: $output" }
    }
}
$hashes = Get-ChildItem -LiteralPath $OutputDir -Filter '*.bmp' | Get-FileHash | Select-Object -ExpandProperty Hash -Unique
if (@($hashes).Count -ne 1) { throw 'Input dumps differ across repeats or byte orders.' }
$path = Join-Path $OutputDir 'zero.bmp'
$output = & $Exe --dump 0 $path --demo off --print-state
if ($LASTEXITCODE -ne 0 -or $output -ne 'STATE speed=0 mode=0 heat=0 focus=speed demo=off') { throw "Unexpected off state: $output" }
Remove-Item -LiteralPath $path
foreach ($script in @('+1001', '+0', '+', 'click,', 'click,invalid', 'click extra')) {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $Exe --dump 0 $path --input $script 2>&1 | Out-Null
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    if ($code -ne 2) { throw "Invalid script accepted: $script" }
}
Write-Host 'PASS scripted input, setpoint state, focus cycle and deterministic dumps'
