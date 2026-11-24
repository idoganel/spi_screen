# SIV1 board handoff

This procedure is for the owner of the already provisioned board #2X. COM17 is the XDS110 application UART at 115200 baud. Close any terminal before running a Python serial command. The Python packer requires `cryptography` with `AESSIV`, and the sender and console require `pyserial`.

## Build and load the demo

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 1.0.0.0
powershell -ExecutionPolicy Bypass -File scripts/build-siv.ps1 -Version 1.1.0.0
powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 1.0.0.0 -DryRun
```

Expect an audited manifest version matching each directory, zero warnings in application sources, and a dry-run command for XDS110 `LS4205DO` using `build/siv/1.0.0.0/toolbox/tool_settings.json`.

**Flashing this demo replaces the normal image with a different flash map. It loses the stored pack and saved Wi-Fi settings.** Keep the normal signed build and a copy of the pack available for restoration. Use the established example-key board only. The initial programming operation includes TI boot artifacts for the new map. The UART OTA flow writes vendor slots only.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 1.0.0.0
python -B tools/console.py COM17 1 "SIV INFO"
python -B tools/console.py COM17 30 "SIV KAT"
python -B tools/console.py COM17 10 "SIV BENCH"
```

Expect `SIV BOOT version=1.0.0.0` on reset and `SIV HSM OK`, then `SIV INFO OK` with two 1,118,208-byte slots and staged PSRAM at `0x60001000`. `SIV KAT OK` should report both backends and the interleave/abort cases. `BENCH` prints 48 `SIV DATA` rows with chunk size, source RAM, throughput and busy time, followed by `SIV BENCH OK`. If the HSM fails to initialize, capture the full boot banner and the reported reason before continuing.

```powershell
$v11 = 'build/siv/1.1.0.0/toolbox/primary_vendor_image.sign.bin'
$dir = 'build/siv/1.1.0.0'
python -B tools/siv_pack.py encrypt $v11 "$dir/update.siv" --demo-key
python -B tools/siv_send.py "$dir/update.siv" --port COM17 --verify --install
python -B tools/console.py COM17 2 "SIV STATUS" "SIV REBOOT"
python -B tools/console.py COM17 2 "SIV STATUS" "SIV ACCEPT"
```

Expect `SIV LOAD OK`, `SIV VERIFY OK`, and `SIV INSTALL OK`. The latter stages `1.1.0.0` in the inactive vendor slot. `SIV REBOOT OK` precedes the reboot and `SIV BOOT version=1.1.0.0`. `STATUS` should show the running version in `TRIAL`. `SIV ACCEPT FAIL reason=otp_policy` is expected. The TI accept API schedules an OTP-capable boot request, so permanent commit is disabled in this build.

## Negative and recovery tests

First use `SIV REJECT`, `SIV REBOOT`, then `SIV STATUS` from the trial to return to `1.0.0.0`. Expect `SIV REJECT OK`, `SIV REBOOT OK`, the `1.0.0.0` banner and an inactive `FAILED` slot. Alternatively, use the board reset button while a trial is running. A boot without accept should also return to `1.0.0.0`.

```powershell
python -B tools/siv_pack.py encrypt $v11 "$dir/bad-tag.siv" --demo-key --flip v
python -B tools/siv_pack.py encrypt $v11 "$dir/wrong-ad.siv" --demo-key --version 1.1.0.1
python -B tools/siv_pack.py encrypt $v11 "$dir/truncated.siv" --demo-key --truncate 1
python -B tools/siv_send.py "$dir/bad-tag.siv" --port COM17 --install
python -B tools/siv_send.py "$dir/wrong-ad.siv" --port COM17 --verify --install
python -B tools/siv_send.py "$dir/truncated.siv" --port COM17 --verify
```

Expect a transport `LOAD OK` in all three cases. Bad tag fails install with `reason=tag`. Authenticated wrong AD passes verify and fails install with `reason=ad_version`. Truncation fails verify with `reason=container`. Capture `SIV STATUS` before and after. The candidate must not become staged. `--flip header`, `--flip ad`, and `--flip c` can also be checked; expect `reason=container` for flags and `reason=tag` for the latter two.

Flash `1.1.0.0` directly to exercise downgrade detection with a newer primary image.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 1.1.0.0
$v10 = 'build/siv/1.0.0.0/toolbox/primary_vendor_image.sign.bin'
python -B tools/siv_pack.py encrypt $v10 "$dir/older.siv" --demo-key
python -B tools/siv_send.py "$dir/older.siv" --port COM17 --verify --install
powershell -ExecutionPolicy Bypass -File scripts/flash-siv.ps1 -Version 1.0.0.0
```

Expect `SIV VERIFY OK` then `SIV INSTALL FAIL reason=downgrade` before restoring `1.0.0.0` for the remaining trials.

For power loss, submit `update.siv` with `--install` and remove power after `SIV DATA writing_slot=…` and before `SIV INSTALL OK`. Power it up and query `STATUS`. Expect the old image `1.0.0.0` to boot. The interrupted slot must not be running. Retry upload/install with uninterrupted power and expect a successful trial. Repeat `REJECT`/`REBOOT` and confirm rollback. Add `--corrupt-chunk 0` to a sender run to exercise a retry with good final CRC.

## Restore the normal image

From the normal build worktree use `scripts/build-fw.ps1` if needed, then `powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun` to verify the normal settings path. Run `scripts/flash.ps1` from that same worktree. Expect the `SPI SCREEN` boot banner, then reload the asset pack and re-enter the saved Wi-Fi settings through the normal workflow.
