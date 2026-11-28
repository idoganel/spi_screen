param([ValidateSet(0, 1)][int]$Wifi = 1, [ValidateSet(0, 1)][int]$HsmI2s = 0,
      [string]$LiteBuild, [string]$Version, [ValidateSet(0, 1)][int]$SivOta = 0,
      [string]$Mb16Build, [ValidateRange(4, 1020)][int]$NvsKb = 128)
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
if ($HsmI2s) {
    $text += @'

// Direct TI driver instances for the I2S/HSM test, separate from PSA.
rtos.useTimeSlicing = true;
scripting.addModule("/ti/drivers/AESCMAC").addInstance().$name = "CONFIG_HSMI2S_CMAC";
scripting.addModule("/ti/drivers/AESCTR").addInstance().$name = "CONFIG_HSMI2S_CTR";
scripting.addModule("/ti/drivers/SHA2").addInstance().$name = "CONFIG_HSMI2S_SHA";
var rng = scripting.addModule("/ti/drivers/RNG");
rng.rngReturnBehavior = "RNG_RETURN_BEHAVIOR_POLLING";
rng.addInstance().$name = "CONFIG_HSMI2S_RNG";
'@
    if (-not $Wifi) {
        $text += @'

var hsm = scripting.addModule("/ti/drivers/HSM");
hsm.usePsramWithCrypto = false;
hsm.useFlashWithCrypto = false;
'@
    }
}
$output = 'build/fw'
if ($LiteBuild) {
    if ($LiteBuild -notmatch '^build/ota-lite/0\.\d+\.\d+\.\d+/[AB]$' -or
        $LiteBuild.Split('/')[2] -cne $Version -or $Wifi -ne 1) {
        throw 'Invalid lite build path, version or Wi-Fi selection.'
    }
    $output = $LiteBuild
    $text += @"

// Two TI GPEs of each type, plus two sectors for the lite Wi-Fi profile.
memory.ota = true;
memory.ti_btl2_slot1_size_kb = 160;
memory.wsoc_code_slot1_size_kb = 256;
memory.vendor_specific_max_size_kb = 8;
action.primary_vendor_image_version = "$Version";
rtos.heapSize = 294912;
"@
}
if ($Mb16Build) {
    if ($Mb16Build -notmatch '^build/mb16/0\.\d+\.\d+\.\d+$' -or
        $Mb16Build.Split('/')[2] -cne $Version -or $Wifi -ne 1 -or $LiteBuild) {
        throw 'Invalid 16 MB build path, version or Wi-Fi selection.'
    }
    $output = $Mb16Build
    # W25Q12PW (16 MB) with Toolbox OTA: two equal vendor slots of vendor_app_slot1_size_kb each, capped by
    # Mem_cfg at 8 MiB. BL2 and WSOC keep TI's default 400/450 KB slots, so only the vendor slots grow.
    # The 1,280 KB asset store (P2) stays in vendor_specific, in front of both slots, so no vendor slot
    # erase can reach it. NVS stays at the 4 MB value (128 KB): nothing here links NVOCMP.
    # Setting the flash type resets the sizes below, so they follow it.
    $text += @"

memory.flash_device_type = "W25Q12PW";
memory.flash_device_size = 16;
memory.ota = true;
memory.nvs_data_max_size_kb = $NvsKb;
memory.vendor_specific_max_size_kb = 1280;
action.primary_vendor_image_version = "$Version";
"@
}
if ($SivOta) {
    $text += @'

// Dedicated instances for verify-only SIV. Wi-Fi retains its existing PSA settings.
scripting.addModule("/ti/drivers/AESCTR").addInstance().$name = "CONFIG_SIV_CTR";
scripting.addModule("/ti/drivers/AESCMAC").addInstance().$name = "CONFIG_SIV_CMAC";
'@
}
$path = Join-Path $root "$output/spi_screen.syscfg"
$text += [Environment]::NewLine
if (-not (Test-Path -LiteralPath $path) -or [IO.File]::ReadAllText($path) -cne $text) {
    [IO.File]::WriteAllText("$path.tmp", $text, [Text.Encoding]::ASCII)
    Move-Item -LiteralPath "$path.tmp" -Destination $path -Force
}
