# O1b2 board handoff

Use #2X with the 4 MiB IS25WJ032F, XDS110 `LS4205DO`, stacked 8 MiB PSRAM and
UART `COM17` at 115200 8N1. Use a bench Wi-Fi network and keep the apps at
major zero. The SIV key is the public RFC demo key.

## Prepare and flash

Run at the repository root. Build before erasing. Wait for the signed audits
and use the staged Toolbox printed by the flash script.
Use a Python environment with `cryptography` and its `AESSIV` backend
for the pack and corruption commands.

```powershell
foreach ($version in '0.1.0.0', '0.2.0.0', '0.3.0.0') {
    powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B VERSION=$version"
    if ($LASTEXITCODE) { throw "Build failed for $version" }
}
foreach ($minor in 2, 3) {
    $image = "build/ota-lite/0.$minor.0.0/B/toolbox/primary_vendor_image.sign.bin"
    python -B tools/siv_pack.py encrypt $image "build/o1b2-$minor.siv" --demo-key --chunk 4096
    if ($LASTEXITCODE) { throw "Pack failed for 0.$minor.0.0" }
}
powershell -ExecutionPolicy Bypass -File scripts/flash-ota-lite.ps1 -Version 0.1.0.0 -Variant B -DryRun
$tb = (Resolve-Path 'build/fw/toolbox-runtime/simplelink-wifi-toolbox.exe').Path
$temp = (Resolve-Path 'build/ota-lite/0.1.0.0/B/temp').Path
$device = @('--temp_dir', $temp, 'programmer', '-i', 'XDS110', '-param1', 'LS4205DO')
```

Close the serial terminal. The layout-change erase clears flash data, including
saved Wi-Fi credentials. Expect a successful erase before programming.

```powershell
& $tb @device full_flash_erase --flash_type IS25WJ032F --enable_ota --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
if ($LASTEXITCODE) { throw 'OTA layout erase failed' }
powershell -ExecutionPolicy Bypass -File scripts/flash-ota-lite.ps1 -Version 0.1.0.0 -Variant B
```

On UART expect `SPI SCREEN OTA LITE version=0.1.0.0`, `LCD INIT OK` and
`SYS VERSION 0.1.0.0` from `SYS VERSION`. The LCD shows the version, Wi-Fi
state and an idle OTA bar. Enter `WIFI JOIN <ssid> <password>` and wait for
`WIFI UP ip=...`. Enter `WIFI SAVE <ssid> <password>` with the same credentials.
After the reset expect `WIFI PROFILE saved`, `WIFI joining saved profile`
and `WIFI UP`. For OPEN or WPA3 use the security name and hex arguments
documented in the lite handoff. [Wi-Fi console syntax](O1b-board-handoff.md#erase-and-program-0100)

Take the baseline fuse reading with the UART terminal closed and the board
running the primary image. The programmer read resets the board, so take it
before staging any update. Save all fuse table rows.

```powershell
& $tb @device get_fuse_data --flash_type IS25WJ032F --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/o1b2-fuses-before.txt
if ($LASTEXITCODE) { throw 'Fuse baseline failed' }
$ip = '<IPv4 from WIFI UP>'
curl.exe "http://$ip/status"
python -B tools/siv_push.py $ip --status
```

Expect `/status` to return 0.1.0.0 and Wi-Fi up, and `--status` to show
slot 1 running `UPDATED`, slot 2 `FAILED` on erased flash, `trial:false`
and `accept_reason:"no_trial"`.

## Measure 0.2.0.0 at three caps

On D9 builds the boot cap is 250 KB/s. The commands below set each cap
explicitly. `--rate 0` selects uncapped for one request.

For each rate in 0, 250 and 125, send `AUDIO TONE 1000 60000` and
`AUDIO STATUS` on UART immediately before the upload. From a second shell
poll `--status` and sample `LV STATS` and `AUDIO STATUS` on UART during and
after the upload. Use `LV STATS` refresh FPS as the status screen's actual
redraw cadence. Its labels and bar update at 4 Hz when data changes.

```powershell
python -B tools/siv_push.py $ip build/o1b2-2.siv --install --rate 0
# Repeat with --rate 250 and --rate 125 after rolling back each earlier trial.
python -B tools/siv_push.py $ip --status
python -B tools/siv_push.py $ip --reboot
```

Expect `erasing` for approximately 10 s on an unprepared slot, then
`writing`, increasing bytes and a changing bar, then `staged:true` and
slot 2 `STAGED` with reboot pending. A second install or accept during the
transfer or while staged returns 409. `--reboot` returns HTTP 202 before
reset. On UART expect `OTA TRIAL version=0.2.0.0` and the saved-profile
rejoin. Refresh `$ip` from UART after each reboot. The LCD shows the new
version, `OTA trial` and the Wi-Fi address. `--status` expects slot 2
running `TRIAL`, slot 1 the previous primary, and `accept:true`.

After the first two measurements, run `--reject` and `--reboot`, or issue
`OTA REJECT` and `OTA REBOOT` on UART. Expect a return to running primary
0.1.0.0 and slot 2 `FAILED`, allowing 0.2.0.0 to be staged again. Keep the
third trial running for accept.

| Cap KB/s | End-to-end KB/s | Data KB/s | Start ms | Max write µs | Refresh FPS | Δ underruns / recoveries / errors | HTTP / listener stack free |
|---:|---:|---:|---:|---:|---:|---|---|
| 0 | board pending | board pending | board pending | board pending | board pending | board pending | board pending |
| 250 | board pending | board pending | board pending | board pending | board pending | board pending | board pending |
| 125 | board pending | board pending | board pending | board pending | board pending | board pending | board pending |

Capture all `OTA DATA install` JSON and check that uncapped data throughput
reaches about 125 KB/s. Expect a silent audio pause during erase and tone
resumption during writes, with no additional underruns, recoveries or errors.
`max_write_us` is the RTC elapsed time around the longest write call and
bounds the masked interval from above. If it exceeds the roughly 46 ms ring,
measure the IRQ-disabled portion separately. If writes exhaust the ring,
try smaller PSA writes or a short audio pause per write.

## Accept, compare fuses, then reject the other slot

```powershell
python -B tools/siv_push.py $ip --accept
python -B tools/siv_push.py $ip --status
python -B tools/siv_push.py $ip --reboot
```

Expect `reboot_pending:true` after accept. After reboot, 0.2.0.0 rejoins
Wi-Fi as slot 2 running primary `UPDATED`, slot 1 `FAILED`, and
`trial:false`. Close the terminal again and read the fuses.

```powershell
& $tb @device get_fuse_data --flash_type IS25WJ032F --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/o1b2-fuses-after.txt
if ($LASTEXITCODE) { throw 'Fuse comparison read failed' }
$before = @(Get-Content build/o1b2-fuses-before.txt | Where-Object { $_ -match '^\s*\|.*FUSE_' })
$after = @(Get-Content build/o1b2-fuses-after.txt | Where-Object { $_ -match '^\s*\|.*FUSE_' })
if (!$before.Count -or !$after.Count -or (Compare-Object $before $after)) {
    throw 'STOP. Fuse table differs or could not be extracted.'
}
```

**Stop and report on any difference.** Compare all fuse table values in
both logs, including both vendor application rollback counters and the
boot, WSOC and vendor SBL counters. Keep both logs and the status output.
Power cycle after the comparison and confirm 0.2.0.0 remains primary and
joins with the saved profile. [Fuse field names](SIV2-board-handoff.md#3-commit-and-compare-fuses)

```powershell
python -B tools/siv_push.py $ip build/o1b2-3.siv --install
python -B tools/siv_push.py $ip --reboot
# Refresh $ip if DHCP changed it.
python -B tools/siv_push.py $ip --status
python -B tools/siv_push.py $ip --reject
python -B tools/siv_push.py $ip --reboot
```

Expect 0.3.0.0 trial in slot 1, followed by rollback to 0.2.0.0 primary
in slot 2. Expect the saved profile to join on both boots.

## Negative cases and Wi-Fi interruption

While running 0.2.0.0 primary, verify the good 0.3.0.0 file, then exercise
install failures. The board should still run 0.2.0.0 after every failure.

```powershell
python -B tools/siv_push.py $ip build/o1b2-3.siv --verify
python -B tools/siv_pack.py corrupt build/o1b2-3.siv build/o1b2-first-tag.siv --flip v --index 0
python -B tools/siv_pack.py corrupt build/o1b2-3.siv build/o1b2-late-tag.siv --flip c --index 1
python -B tools/siv_pack.py corrupt build/o1b2-3.siv build/o1b2-short.siv --truncate 1
foreach ($name in 'first-tag', 'late-tag', 'short', '2') {
    python -B tools/siv_push.py $ip "build/o1b2-$name.siv" --install
    if (!$LASTEXITCODE) { throw "Unexpected success for $name" }
    python -B tools/siv_push.py $ip --status
}
```

Expect `tag` with zero writes for the first tag, `tag` with cancel/clean
and slot 1 `READY` for the late tag, `container` for the short length and
`downgrade` for the current version.

```powershell
$old = 'build/ota-lite/0.1.0.0/B/toolbox/primary_vendor_image.sign.bin'
$new = 'build/ota-lite/0.3.0.0/B/toolbox/primary_vendor_image.sign.bin'
python -B tools/siv_pack.py encrypt $old build/o1b2-old.siv --demo-key --chunk 4096
python -B tools/siv_pack.py encrypt $new build/o1b2-major.siv --demo-key --chunk 4096 --version 1.0.0.0
python -B tools/siv_pack.py encrypt $new build/o1b2-chunk8.siv --demo-key --chunk 8192
$oversize = [IO.File]::Create((Join-Path (Get-Location) 'build/o1b2-oversize.siv'))
try { $oversize.SetLength(1600000) } finally { $oversize.Dispose() }
foreach ($name in 'old', 'major', 'chunk8', 'oversize') {
    python -B tools/siv_push.py $ip "build/o1b2-$name.siv" --install
    if (!$LASTEXITCODE) { throw "Unexpected success for $name" }
}
```

Expect `downgrade`, `otp_major`, `chunk` and HTTP 413 respectively. Check zero
`ms_start` and no new staged image. Idle accept, reject and reboot return
409. The host route, parser and corruption fixtures cover the remaining
tag, header, ordering and exact-length cases.

Start `python -B tools/siv_push.py $ip build/o1b2-3.siv --install --rate 25`.
When `--status` shows writing, disconnect the bench AP. Repeat with the
AP disconnected during erase if the inactive slot needs preparation.
Expect the socket to fail and the firmware to report `wifi` or
`disconnect` and clean the inactive slot. Restore the AP and rejoin, then
check `--status` for `active:false`, no reboot pending and an inactive
`READY` slot. Retry the good file, boot it as a trial, then reject and
reboot to 0.2.0.0.

## Restore the product

Close UART and erase again with the product geometry. This clears the bench
profile. Expect the normal product boot banner and screen after flashing.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
if ($LASTEXITCODE) { throw 'Product build failed' }
& $tb @device full_flash_erase --flash_type IS25WJ032F --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
if ($LASTEXITCODE) { throw 'Product layout erase failed' }
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
```

## Sunday demo (five minutes)

Before the demo, flash 0.1.0.0, save Wi-Fi, read the baseline fuses and pack
0.2.0.0. Leave the board on its original primary.

1. **0:00** Show 0.1.0.0 and the IPv4 address on the LCD. Run
   `python -B tools/siv_push.py $ip --status` to show slot 1 as primary.
2. **0:45** Send `AUDIO TONE 1000 60000` on UART and run
   `python -B tools/siv_push.py $ip build/o1b2-2.siv --install --rate 250`.
   Show erasing, writing and the filling bar, then staged. Point out the
   data rate and max write time in the response.
3. **2:00** Run `python -B tools/siv_push.py $ip --reboot`. Show the
   0.2.0.0 trial banner on the LCD and the saved profile rejoining.
4. **3:15** Refresh `$ip` as needed, then run `--accept`, `--reboot` and
   `--status` with the same tool. Show slot 2 running primary 0.2.0.0.
5. **4:15** Power cycle and show 0.2.0.0 and the Wi-Fi address again. Run the
   fuse comparison immediately after the demo, before any further update.
