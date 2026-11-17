param([ValidateSet(0, 1)][int]$Wifi = 1)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$text = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'spi_screen.syscfg') -Raw
if ($Wifi) {
    $text += @'

// Adapted from doom_cc35/configure-memory.ps1 and SDK network_terminal.
rtos.useTimeSlicing = true;
rtos.timerTaskPriority = 9;
rtos.heapSize = 327680;
scripting.addModule("/ti/drivers/CryptoKeyKeyStore_PSA");
'@
}
$text | Set-Content -LiteralPath (Join-Path $root 'build/fw/spi_screen.syscfg') -Encoding ASCII
