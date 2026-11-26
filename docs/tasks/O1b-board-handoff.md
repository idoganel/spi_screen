# O1b board handoff

Use board #2X with the 4 MiB IS25WJ032F, stacked 8 MiB PSRAM, XDS110 serial
`LS4205DO` and UART1 at 115200 8N1 (COM17 on the Day 2 setup). Keep the
existing SDK example-key activation and major-zero versions. See the
[lite partition map](../memory-map.md#o1b-lite-ota-on-4-mib).

## Erase and program 0.1.0.0

From the repo root, build and print the board commands.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_OTA_LITE=1 VERSION=0.1.0.0"
powershell -ExecutionPolicy Bypass -File scripts/flash-ota-lite.ps1 -Version 0.1.0.0 -Variant A -DryRun
```

1. Close the UART terminal. Run the printed `full_flash_erase` command once
   when moving from the product or the standalone SIV demo to the lite layout.
   The command includes `--flash_type IS25WJ032F --enable_ota --activation_type
   sdk_example_key --psram_type STACKED_PSRAM_AP_8M`. It erases the installed
   firmware and saved data. Wait for the erase to finish successfully before
   programming. [Day 2 layout-change evidence](../software-limitations.md#19-toolbox-programming-leaves-stale-slots-when-the-flash-layout-changes-board-confirmed)
2. Run the printed `programming` command using
   `build/ota-lite/0.1.0.0/A/toolbox/tool_settings.json`, or run the script
   without `-DryRun`. Expect Toolbox to program the boot sector and the primary
   BL2, WSOC and vendor images successfully.
3. Reopen the UART and reset the board. Expect
   `SPI SCREEN OTA LITE version=0.1.0.0 build=<git-sha>`, `LCD INIT OK`
   and the prompt. Variant A clears the LCD to black. Enter `SYS VERSION`
   and expect `SYS VERSION 0.1.0.0`. `AUDIO TONE 1000 500` should play a
   half-second tone on the existing I2S setup and print
   `AUDIO tone; stops after duration`.
4. Enter `WIFI JOIN <ssid> <password>` for WPA2. For OPEN or WPA3, use
   `WIFI JOIN OPEN <hex-ssid> <empty-password>` (a trailing space after the
   hex SSID) or `WIFI JOIN WPA3 <hex-ssid> <hex-password>`. Expect
   `HTTP READY port=80` and then `WIFI UP ip=<DHCP address>`.
   From the same network, `curl http://<DHCP-address>/status` should return
   HTTP 200 with `version:"0.1.0.0"` and a Wi-Fi snapshot showing `"up":true`.
5. To exercise persistence, use the same arguments with `WIFI SAVE`.
   Expect `WIFI PROFILE applying on reboot`, the same version banner,
   `WIFI PROFILE saved`, `WIFI joining saved profile`, and `WIFI UP` with a
   DHCP address. Power-cycle and check that the profile joins again. Enter
   `WIFI FORGET` and expect `WIFI PROFILE forgotten` on reboot and Wi-Fi down.
   Use disposable bench credentials. The profile sectors contain the SSID and
   passphrase and use a CRC for integrity.

Variant B uses the same partition map. To test its display, build
`CC35_OTA_LITE=1 VERSION=0.2.0.0 OTA_LITE_VARIANT=B` and use
`scripts/flash-ota-lite.ps1 -Version 0.2.0.0 -Variant B -DryRun` for its
commands. The LCD should show `SPI Screen 0.2.0.0`, Wi-Fi state and an empty
OTA progress bar. Confirm `SYS VERSION 0.2.0.0` on the UART. Progress comes
from the O1a update handler when it is connected to `ota_lite_set_progress()`.
These commands exercise programmer installation. The Wi-Fi update and trial
boot require the combined O1a build.

## Return to the product image

Build the product with `powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1`.
Close the UART terminal and run the erase below from the repo root, then flash.

```powershell
& 'C:/ti/simplelink_wifi_toolbox_win_4_3_23/simplelink-wifi-toolbox.exe' --temp_dir build/fw/temp programmer -i XDS110 -param1 LS4205DO full_flash_erase --flash_type IS25WJ032F --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1
```

Expect the normal `SPI SCREEN build=...` banner and product LVGL UI. The
layout-change erase clears the lite profiles and any previous asset store.

## Combined O1a trial

Build both versions with `CC35_OTA_LITE=1 CC35_SIV_OTA=1` after integrating
O1a. Carry its gated source entries into the lite source selection and have
the lite HTTP client dispatch O1a's upload route before the status-only
fallback. Publish progress to `ota_lite_set_progress()` and keep the FWU
chunk, driver workspaces and task stack in internal RAM. Check the combined
signed size and map. On #2X confirm Wi-Fi and HTTP from both running vendor
slots, the version banner after trial, accept/reboot, reuse of the previous
slot, and unchanged fuse reports. Test the saved profile across a slot switch
and record `MEM` and `WIFI STATS` after join and during an update. Variant B
has 32,323 B free in the ordinary DMEM region before O1a. Use the O1a handoff
for the update commands.
