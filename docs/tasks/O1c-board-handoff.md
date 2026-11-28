# O1c board handoff: 16 MB flash, full product, Wi-Fi install

Board #2X with the **W25Q12PW 16 MB** main flash fitted (2026-11-29), XDS110 `LS4205DO`, stacked 8 MiB PSRAM, UART
`COM17` 115200 8N1, a bench Wi-Fi network. Everything below is untested on hardware: this was built and audited offline
only. The commands print what they will run before they run it. Read "What can go wrong" at the end once.

Use a Python environment with `cryptography` and its `AESSIV` backend for the packing and corruption commands.
The apps stay at major zero (software-limitations #20). The SIV key is the public RFC demo key.

## 1. Build (once, about 10 min)

Run at the repository root. Close every serial terminal and the panel before step 3.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-16mb-demo.ps1
```

This builds the demo preset (`CC35_DEMO=1 CC35_FLASH_MB=16`) as 0.3.0.0 and 0.4.0.0 into `build/mb16/<version>`, runs
the 16 MB audit on each (it must print `P2+A5+X2 audit passed ... 65,536 B required headroom`), packs
`build/mb16/update-0.4.0.0.siv` (4 KiB chunks) and two tampered copies, `update-0.4.0.0-tampered.siv` (chunk 0, rejected
before any erase) and `update-0.4.0.0-tampered-late.siv` (chunk 1, rejected after the erase). Expect signed images of
about 1,773,696 B and a vendor slot budget of 6,750,228 B.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/flash-16mb.ps1 -Version 0.3.0.0 -DryRun
```

The dry run prints the three Toolbox commands in order (step 2, 3 and 4) and the settings file with absolute paths.
All of them use the staged Toolbox in `build/fw/toolbox-runtime`.

## 2. Check the flash, then erase it

```powershell
$tb = (Resolve-Path 'build/fw/toolbox-runtime/simplelink-wifi-toolbox.exe').Path
$temp = (Resolve-Path 'build/mb16/0.3.0.0/temp').Path
$device = @('--temp_dir', $temp, 'programmer', '-i', 'XDS110', '-param1', 'LS4205DO')
& $tb @device detect_flash_type
```

Read-only. Expect it to name `W25Q12PW`. If it names another type or none, stop: the flash isn't fitted or wired as
expected, and nothing has been erased yet.

```powershell
& $tb @device full_flash_erase --flash_type W25Q12PW --enable_ota --activation_type sdk_example_key --psram_type STACKED_PSRAM_AP_8M
if ($LASTEXITCODE) { throw '16 MB erase failed' }
```

Needed once for a new layout ([software-limitations #19](../software-limitations.md#19-toolbox-programming-leaves-stale-slots-when-the-flash-layout-changes-board-confirmed)).
It clears the asset store and all saved data (there was nothing saved on the new chip). It touches no fuse.
A 16 MB erase takes longer than the 4 MB one; wait for the prompt to return and the exit code 0.

## 3. Program 0.3.0.0

```powershell
powershell -ExecutionPolicy Bypass -File scripts/flash-16mb.ps1 -Version 0.3.0.0
```

Expect the Toolbox to finish with exit code 0 and no `ERROR` or `Timeout occur` in its log (the script checks and says
`FLASH 16MB error:` otherwise). The programmer waits up to 300 s for the bootloader (`--erase_timeout 300`).

If the board does not boot after a plain flash, the debug-start variant `programming_and_debug` is the fallback the 4 MB
runs needed once (software-limitations #19); only try it after an erase with the layout above.

## 4. First boot (UART COM17)

Expect, in this order:

```text
SPI SCREEN build=<sha> ... flash=W25Q12PW UART1=115200 ...
SPI SCREEN version=0.3.0.0 flash_mb=16
...
LCD INIT OK
HTTP READY port=80   (after WIFI JOIN)
```

On a fresh chip the asset store is empty (`ASSET STORE absent`), the built-in short pack plays. Join Wi-Fi (the product
does not remember it across resets, so repeat this after every reboot below):

```text
WIFI JOIN <ssid> <password>
```

or `tools/wifi.py` / the panel's Reconnect. Expect `WIFI UP ip=<ip>`. Then:

```text
BENCH INFO
OTA STATUS
```

`BENCH INFO` must contain `ota=install flash_mb=16 version=0.3.0.0`. `OTA STATUS` returns JSON with slot 1 running,
`UPDATED`, `primary:true`, version 0.3.0.0, slot 2 `FAILED` or `UNKNOWN` on erased flash, `"trial":false`,
`"accept_reason":"no_trial"`. The panel shows Install for `ota=install`. Run the fan, video and demos as usual: the
UI is the normal product.

If `OTA STATUS` says `slot_query`, or `OTA TRIAL`/`SYS` prints nothing about OTA, the FWU init failed at boot: stop and
send the UART log.

## 5. Fuse baseline (UART and panel closed)

```powershell
& $tb @device get_fuse_data --flash_type W25Q12PW --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/o1c-fuses-before.txt
if ($LASTEXITCODE) { throw 'Fuse baseline failed' }
```

The read resets the board; join Wi-Fi again afterwards. All rollback counters must read 0 (as on the 4 MB board).

## 6. Install 0.4.0.0, trial, rollback

```powershell
$ip = '<IPv4 from WIFI UP>'
python -B tools/siv_push.py $ip --status
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0.siv --install --rate 250
```

Expect: the call blocks for the **slot erase** (about 40 s, possibly up to 75 s on the Winbond) with no data sent. In
that time the audio is silent, the video freezes and the panel/`--status` (poll from a second shell) says `erasing`;
the LCD flickers or stalls briefly per sector. Then `writing` with rising `percent`, about 7 to 14 s at 250 to
125 KB/s, then the JSON with `"ok":true,"staged":true`, `chunks:434`, `ms_start` the erase time and `max_write_us`.
`--status` then shows slot 2 `STAGED`, reboot pending. A second install or accept now returns 409 `reboot_pending`.

```powershell
python -B tools/siv_push.py $ip --reboot
```

HTTP 202, then the board resets. UART: `OTA TRIAL version=0.4.0.0`. Join Wi-Fi again (new `$ip` if DHCP changed it).
`--status`: slot 2 `TRIAL` running, slot 1 primary 0.3.0.0, `"accept":true`. The panel's header shows 0.4.0.0.

Rollback first (what the demo shows to an audience that worries about a bad update):

```powershell
python -B tools/siv_push.py $ip --reject
python -B tools/siv_push.py $ip --reboot
```

Expect `reboot_pending:true`, then after the reset 0.3.0.0 running as slot 1 primary, slot 2 `FAILED`, no `OTA TRIAL`
line. Join again.

## 7. Negative cases (board on 0.3.0.0 after the rollback)

The tampered files carry version 0.4.0.0, so run them now, while 0.3.0.0 is primary: a board that already runs
0.4.0.0 refuses them as `downgrade` before authenticating anything.

```powershell
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0-tampered.siv --install   # chunk 0
python -B tools/siv_push.py $ip --status
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0-tampered-late.siv --install   # chunk 1
python -B tools/siv_push.py $ip --status
```

Expect for the first: HTTP 422 `reason:"tag"`, `chunks:0`, `ms_start:0`, within about a second, slot 2 untouched. For the
second: the erase wait, then HTTP 422 `reason:"tag"` after a second wait while the board cleans the slot, slot 2 `READY`
afterwards and 0.3.0.0 still running. A good file installs normally afterwards.

## 8. Install again, accept, compare fuses

```powershell
python -B tools/siv_push.py $ip build/mb16/update-0.4.0.0.siv --install --rate 250
python -B tools/siv_push.py $ip --reboot
# join Wi-Fi again, then:
python -B tools/siv_push.py $ip --accept
python -B tools/siv_push.py $ip --reboot
```

The slot is `READY` after the late tampered file and `FAILED` after a rejected trial; either way expect the erase wait
(none if it is already `READY` and clean). After the last reboot: slot 2 running, primary, `UPDATED`, version 0.4.0.0, `trial:false`, slot 1
`FAILED`. Close the panel and UART, then:

```powershell
& $tb @device get_fuse_data --flash_type W25Q12PW --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/o1c-fuses-after.txt
if ($LASTEXITCODE) { throw 'Fuse comparison read failed' }
$before = @(Get-Content build/o1c-fuses-before.txt | Where-Object { $_ -match '^\s*\|.*FUSE_' })
$after = @(Get-Content build/o1c-fuses-after.txt | Where-Object { $_ -match '^\s*\|.*FUSE_' })
if (!$before.Count -or !$after.Count -or (Compare-Object $before $after)) {
    throw 'STOP. Fuse table differs or could not be extracted.'
}
```

**Stop and report on any difference** ([fuse field names](SIV2-board-handoff.md#3-commit-and-compare-fuses)). Then power
cycle: 0.4.0.0 must stay primary.

## 9. Demo script (five minutes)

Before: flash 0.3.0.0, join Wi-Fi, take the fuse baseline, keep the panel open, rejoin after the fuse read.

1. **0:00** Show the product: UI, a video clip, the fan. Panel header 0.3.0.0, `Install` available.
2. **1:00** `--install --rate 250`. Say that the board erases the 6.4 MB inactive slot first (about 40 s: audio paused,
   screen still), then writes at the capped rate. Start no video during the erase.
3. **2:30** `writing` with the progress; when `staged` appears, play the video again (it can run while the rest of the
   sequence finishes). `--reboot`, rejoin, show the `OTA TRIAL 0.4.0.0` banner.
4. **3:30** `--reject`, `--reboot`: back on 0.3.0.0 (the rollback). Rejoin.
5. **4:15** Install again if time allows, or just `--accept` after the first install in a shorter run.

## 10. Back to the 4 MB board

The 16 MB image won't boot on the old IS25WJ032F and vice versa. Refit the old flash, erase with
`full_flash_erase --flash_type IS25WJ032F ... --psram_type STACKED_PSRAM_AP_8M` (add `--enable_ota` for the lite
image), and flash with `scripts/flash.ps1` or `scripts/flash-ota-lite.ps1`. Those scripts are unchanged.

## What can go wrong (not verified)

| Risk | Sign | What to do |
|---|---|---|
| The programmer rejects the layout or times out | Toolbox log `ERROR` / `Timeout occur` in step 3 | Send `build/mb16/0.3.0.0/temp/**/logs`. Retry once with `$env:...` untouched; the erase timeout is already 300 s |
| Boot loop after flashing | No banner on UART | Rebuild with `CC35_NVS_KB=1020` (TI's 16 MB default) and repeat steps 2 and 3 |
| Slot erase slower than expected | `--install` blocks more than 120 s | `siv_push.py` times out at 120 s per operation; the board continues. Check `--status`, then `--reject`-style cleanup is not needed: retry the install after it reports `failed` and the slot `READY` or `FAILED` |
| Wi-Fi gone after the reset | `--status` unreachable | `WIFI JOIN` again (the product has no saved profile) |
| Hang during the erase | UART silent, panel frozen for more than 2 minutes | Power cycle: the primary slot is never written, the old image boots. The product's HTTP worker stack is in PSRAM (the lite image's was in DMEM); the SDK switches to a DMEM stack around the erase (FlashWFF3.c:79 to 135), which the board has not exercised for this caller yet |
