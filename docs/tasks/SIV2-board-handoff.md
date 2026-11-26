# SIV2 board handoff

> **Board findings 2026-11-27 (read first):** run `full_flash_erase --enable_ota` once after the product image (software-limitations #19), and use **major version 0** (for example 0.1.0.0 → 0.2.0.0 → 0.3.0.0 instead of 1.0.0.0 → 1.1.0.0 → 1.2.0.0): BL2 doesn't boot major 1 (#20). Results so far: `docs/board-day1-results.md`, Day 2.

Use the already activated example-key board #2X, XDS110 serial `LS4205DO`, and application UART `COM17` at 115200 baud. Close the terminal before each Python serial command or Toolbox operation. The packer needs Python `cryptography` with `AESSIV`. The sender and console require `pyserial`.

**Flashing the demo replaces the normal flash map and erases the asset pack and saved Wi-Fi settings.** Keep the normal signed build and a copy of the pack available before starting.

## 1. Build, flash and check the demo

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 1.0.0.0
powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 1.1.0.0
powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 1.2.0.0
powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 1.0.0.0 -DryRun
powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 1.0.0.0
python -B tools/console.py COM17 2 "SIV INFO" "SIV STATUS"
python -B tools/console.py COM17 60 "SIV KAT"
python -B tools/console.py COM17 60 "SIV BENCH"
```

Expect zero warnings in demo sources on each build. Dry run prints `programmer -i XDS110 -param1 LS4205DO programming --tool_settings` with the version 1.0.0.0 settings path. Reset the board with the UART open to see `SIV BOOT version=1.0.0.0` and `SIV HSM OK`. `INFO` shows two 1,118,208-byte slots and the DMEM update buffers. `STATUS` shows slot 4 running `UPDATED`, with `accept=no reason=no_trial`. `KAT` prints the RFC vectors, round trips, interleave, abort, and tampering before `SIV KAT OK`. `BENCH` prints 48 original timing rows and six `mode=siv2` rows with `us_per_chunk`, followed by `SIV BENCH OK`. Save the timing lines. If the console helper's 120-second command cap expires, use a terminal to capture the complete output before sending another command.

## 2. Verify, install and exercise rollback

```powershell
$v11 = 'build/siv/1.1.0.0/toolbox/primary_vendor_image.sign.bin'
$v12 = 'build/siv/1.2.0.0/toolbox/primary_vendor_image.sign.bin'
$u11 = 'build/siv/1.1.0.0/update.siv'
$u12 = 'build/siv/1.2.0.0/update.siv'
python -B tools/siv_pack.py encrypt $v11 $u11 --demo-key
python -B tools/siv_pack.py encrypt $v12 $u12 --demo-key
python -B tools/siv_send.py $u11 --verify --dry-run
python -B tools/siv_send.py $u11 --verify --port COM17
python -B tools/siv_send.py $u11 --install --port COM17
python -B tools/console.py COM17 3 "SIV STATUS" "SIV REBOOT" "SIV STATUS"
```

Both sender runs should print chunk progress, one `SIV DATA update` line and `SIV UPDATE OK`. Verify has `flash_ms=0 start_ms=0`. The install leaves slot 5 `STAGED`. After `SIV REBOOT OK`, the boot banner is 1.1.0.0. Slot 5 is running `TRIAL`, slot 4 is the previous primary, and status says `accept=yes reason=ready`.

Press the reset button during the trial without issuing `SIV ACCEPT`. Expect 1.0.0.0, slot 4 `UPDATED`, and slot 5 inactive `FAILED` after `SIV STATUS`. Then run the explicit rejection path.

```powershell
python -B tools/siv_send.py $u11 --install --port COM17
python -B tools/console.py COM17 3 "SIV REBOOT" "SIV STATUS"
python -B tools/console.py COM17 3 "SIV REJECT" "SIV REBOOT" "SIV STATUS"
```

Expect `SIV REJECT OK` then `SIV REBOOT OK`, a 1.0.0.0 banner, and the same slot states as the reset-button rollback.

## 3. Commit and compare fuses

Install 1.1.0.0 again and confirm it is staged. Read the fuses before issuing an accept request. The read-only Toolbox utility may reset the device. Check status afterward and re-send the update if the device has lost its pending trial reboot. Then enter the trial and confirm `accept=yes`.

```powershell
python -B tools/siv_send.py $u11 --install --port COM17
python -B tools/console.py COM17 2 "SIV STATUS"
$tb = '.\build\fw\toolbox-runtime\simplelink-wifi-toolbox.exe'
& $tb programmer -i XDS110 -param1 LS4205DO get_fuse_data --flash_type IS25WJ032F --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/siv/fuses-before-1.1.txt
if ($LASTEXITCODE -ne 0) { throw 'Fuse read failed' }
python -B tools/console.py COM17 2 "SIV STATUS"
```

Confirm the fuse read succeeded and captured decoded values. If status has no pending reboot, run `python -B tools/siv_send.py $u11 --install --port COM17` again. Then enter the trial and commit.

```powershell
python -B tools/console.py COM17 3 "SIV REBOOT" "SIV STATUS"
python -B tools/console.py COM17 3 "SIV ACCEPT" "SIV STATUS" "SIV REBOOT" "SIV STATUS"
& $tb programmer -i XDS110 -param1 LS4205DO get_fuse_data --flash_type IS25WJ032F --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/siv/fuses-after-1.1.txt
if ($LASTEXITCODE -ne 0) { throw 'Fuse read failed' }
```

Expect `SIV ACCEPT OK` and `accept=no reason=reboot_pending` before reboot. After reboot the banner is 1.1.0.0 and slot 5 is running primary `UPDATED`. Slot 4 is inactive `FAILED`. Compare the decoded fuse values in both logs, disregarding timestamps. In particular compare all words in these counters.

| Counter | Fuse fields |
|---|---|
| Vendor app | `FUSE_VENDOR_APPLICATION_ROLLBACK_PROTECTION_1`, `FUSE_VENDOR_APPLICATION_ROLLBACK_PROTECTION_2` |
| Boot | `FUSE_BOOT_ROLL_BACK_PROTECTION_1`, `FUSE_BOOT_ROLL_BACK_PROTECTION_2`, `FUSE_BOOT_ROLL_BACK_PROTECTION_3` |
| WSOC | `FUSE_WSOC_FW_ROLLBACK_PROTECTION_1`, `FUSE_WSOC_FW_ROLLBACK_PROTECTION_2`, `FUSE_WSOC_FW_ROLLBACK_PROTECTION_3` |
| Vendor BL3/SBL | `FUSE_VENDOR_SBL_ROLLBACK_PROTECTION_1`, `FUSE_VENDOR_SBL_ROLLBACK_PROTECTION_2`, `FUSE_VENDOR_SBL_ROLLBACK_PROTECTION_3` |

**Stop and report if any fuse value differs.** Save both logs and the boot/status output. A missing fuse read leaves the comparison incomplete. The command and field definitions are in the SDK's `programmer_cli_user_guide.rst.txt:508–526` and `otp_fuses.rst.txt:139–168`.

Press reset and then power cycle separately. After each, expect 1.1.0.0 and slot 5 still running primary `UPDATED`. Then update into the old physical slot and accept again.

```powershell
python -B tools/siv_send.py $u12 --install --port COM17
python -B tools/console.py COM17 3 "SIV STATUS" "SIV REBOOT" "SIV STATUS"
python -B tools/console.py COM17 3 "SIV ACCEPT" "SIV REBOOT" "SIV STATUS"
& $tb programmer -i XDS110 -param1 LS4205DO get_fuse_data --flash_type IS25WJ032F --activation_type sdk_example_key --verbose 2>&1 |
    Tee-Object -FilePath build/siv/fuses-after-1.2.txt
if ($LASTEXITCODE -ne 0) { throw 'Fuse read failed' }
```

Slot 4 goes from `FAILED` to `STAGED`, then running `TRIAL`, then running primary `UPDATED` at 1.2.0.0. Slot 5 becomes inactive `FAILED`. Compare the 1.2 fuse read against the unchanged 1.1 read with the same stop condition.

## 4. Inspect negative cases and interrupted installation

Both successful verify runs below should leave slot status as it was after 1.2.0.0 committed. The first corrupts a UART frame CRC once and should recover.

```powershell
$dir = 'build/siv/1.2.0.0'
python -B tools/siv_send.py $u12 --verify --port COM17 --corrupt-chunk 0
python -B tools/siv_pack.py corrupt $u12 "$dir/bad-first.siv" --flip v
python -B tools/siv_pack.py corrupt $u12 "$dir/bad-later.siv" --flip c --index 1
python -B tools/siv_pack.py corrupt $u12 "$dir/bad-header.siv" --flip header
python -B tools/siv_pack.py corrupt $u12 "$dir/reordered.siv" --swap 0 1
python -B tools/siv_pack.py encrypt $v12 "$dir/second.siv" --demo-key
python -B tools/siv_send.py "$dir/second.siv" --verify --port COM17
python -B tools/siv_pack.py corrupt $u12 "$dir/spliced.siv" --splice "$dir/second.siv" --index 1
foreach ($name in 'bad-first', 'bad-later', 'bad-header', 'reordered', 'spliced') {
    python -B tools/siv_send.py "$dir/$name.siv" --install --port COM17
    python -B tools/console.py COM17 2 "SIV STATUS"
}
```

Expect `SIV UPDATE FAIL reason=tag` for each mutation. The first-chunk failures show `chunks=0 start_ms=0`. A later failure can show one completed chunk, followed by cancel and clean. Neither slot becomes `STAGED` and the primary is still 1.2.0.0.

```powershell
python -B tools/siv_pack.py corrupt $u12 "$dir/truncated.siv" --truncate 1
python -B tools/siv_pack.py corrupt $u12 "$dir/no-final.siv" --drop-last
python -B tools/siv_pack.py corrupt $u12 "$dir/duplicate.siv" --duplicate 0
python -B tools/siv_pack.py corrupt $u12 "$dir/extended.siv" --append $v12
foreach ($name in 'truncated', 'no-final', 'duplicate', 'extended') {
    python -B tools/siv_send.py "$dir/$name.siv" --verify --dry-run
}
python -B tools/siv_pack.py encrypt $v12 "$dir/wrong-version.siv" --demo-key --version 1.2.0.1
python -B tools/siv_pack.py encrypt $v12 "$dir/wrong-major.siv" --demo-key --version 2.0.0.0
python -B tools/siv_send.py "$dir/wrong-version.siv" --install --port COM17
python -B tools/siv_send.py "$dir/wrong-major.siv" --install --port COM17
python -B tools/siv_send.py $u11 --install --port COM17
```

The four malformed lengths fail the host parser. The authenticated version mismatch fails with `reason=ad_version`, the cross-major header with `reason=otp_major`, and the older image with `reason=downgrade`. Each fails before start.

```powershell
python -B tools/siv_send.py $u12 --install --port COM17 --stop-after 1
```

Expect `SIV SEND STOPPED chunks=1`. Open a receive-only terminal. After the 185-second boundary idle deadline and cleanup, expect `SIV UPDATE FAIL reason=timeout`. Then send `SIV STATUS`. The inactive slot should be READY, the running primary still 1.2.0.0, and no reboot pending.

Start `python -B tools/siv_send.py $u12 --install --port COM17` again. Remove power immediately after the sender reports chunk 1 and before `SIV UPDATE OK`. Power up and query `SIV STATUS`. Expect 1.2.0.0 still running from slot 4, no pending reboot, and slot 5 inactive. Retry uninterrupted and expect `SIV UPDATE OK` with the same-version candidate `STAGED` in slot 5. Restore the normal image from this state.

## 5. Restore the normal image

From the normal build worktree, use its saved signed image or build it with `scripts/build-fw.ps1`. Run `powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun` to verify the normal settings path, then run the same command without `-DryRun`. Expect the `SPI SCREEN` boot banner. Reload the asset pack and re-enter the saved Wi-Fi settings.
