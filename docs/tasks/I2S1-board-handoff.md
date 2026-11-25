# I2S1 board procedure

I2S and the HSM sharing the bus on CC35xx is **unverified**. This test targets
board #2X with Wi-Fi stopped. It exercises direct HSM drivers with public
vectors while the existing audio task sends a 1 kHz tone at 44.1 kHz.

## Install the test image

From the repo root, build and program the normal board #2X flash layout.
`build/fw` holds the last firmware variant built.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables CC35_HSM_I2S_TEST=1
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -DryRun
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
```

The test uses the regular P2/X2 map. The vendor pack starts at `0x000DB000`,
Wi-Fi NVS at `0x0021B000`, key storage at `0x0023B000`, and the application at
`0x00245000`. The programming action disables factory reset, fuse updates,
and protected-storage programming. Same-layout programming is configured to
preserve the stored pack and NVS. This app's `WIFI JOIN` takes credentials
each time, so there are no app-managed saved SSIDs or passwords to restore.
Record `ASSET LIST` before and after flashing to verify any saved pack.
A pack held solely in PSRAM can be lost across a power cycle or reflash.

## Wire the DAC, if listening

Power down first. Disconnect any encoder push switch from BP.4.

| PCM5100A module | Board #2X |
| --- | --- |
| BCK | BP.38, GPIO19 |
| LRCK | BP.37, GPIO16 |
| DIN | BP.4, GPIO17 |
| MCLK / MC | GND, BP.22, for the DAC's BCK PLL |
| GND | BP.22 |
| VIN | 5 V, BP.21, for the owner's WeAct DAC/amp module |
| SD | Leave open for the owner's amp configuration |

The suite also runs with the DAC disconnected. The MCU supplies BCK and LRCK
and tracks its own TX DMA completions and flags. Connect the DAC to listen for
glitches, or probe BCK/LRCK/DIN to check the signal independently of the counters.
Use the normal ST7789 setup for LCD observation. See [audio wiring](../audio.md)
and [display wiring](../PLAN.md#hardware).

## Run the suite

Open COM17 (board #2X application UART) at 115200 8N1. Boot freshly or issue
`RESET` and reopen the console. Do not join Wi-Fi. If Wi-Fi was started,
`WIFI LEAVE` must succeed before starting the suite. Switch out of the assets
scene with `LV SCENE fan` if needed. The test pauses LVGL and restores its
prior paused/running state when it releases the HSM buffers.

1. Enter `HSMI2S STATUS`. Expect `active=0` and `reset_needed=0`.
2. Enter `HSMI2S SUITE 60`. Expect `HSMI2S START suite=1 cases=11`, then one
   `HSMI2S CASE` line per case and `HSMI2S END cases=11 ... verdict=...`.
   Listen for a steady tone in each case and a brief gap at transitions.
   The final two cases send repeated fullscreen fills over LCD DMA.
3. For automated collection, close the terminal and run the command below
   in place of step 2. It requires pyserial and saves the unmodified RX bytes
   as well as printing a summary table. Use `--seconds 1` for an 11-second
   smoke test. The full suite is 660 seconds of tone plus setup, drains and
   UART output, so allow 12 minutes after flashing. Budget about 20 minutes
   total for the suite, build, wiring and programming, excluding a later
   return to the default image.

```powershell
python -B tools/hsmi2s.py --port COM17 --seconds 60 --out build/i2s1-board.log
```

To rerun a specific case, enter `HSMI2S RUN MIX 4096 60` or
`HSMI2S RUN MIX 1024 60 lcd`. Run `HSMI2S RUN NONE 1024 60` and
`HSMI2S RUN CPU 1024 60` with the same duration first to populate the control
results. For an LCD run, use `HSMI2S RUN CPU 1024 60 lcd` as the CPU control.
`HSMI2S STATUS` shows the current case and whether an HSM call is pending.
`HSMI2S STOP` ends the current case and suite, and drains the audio. A Wi-Fi
refusal prints `HSMI2S REFUSED reason=wifi`. Asset animation and a running
test print `reason=assets` and `reason=running`, respectively.

## Interpret the log

Order is NONE, CPU, CMAC, CTR, SHA, RNG and MIX, all at 1,024 bytes, then MIX
at 64 and 4,096 bytes, then CPU and MIX at 1,024 bytes with LCD DMA. MIX cycles
CMAC, CTR, HMAC-SHA-256 and RNG. CMAC and HMAC create and reload a volatile
key asset on each call. CTR embeds a fresh copy of the public key in each
command token. RNG generates bytes and has no caller key. Standalone SHA
uses SHA-256. CMAC, SHA and HMAC are compared byte for byte with fixed answers.
For CTR, all output bytes contribute to fixed checksums, one CRC32 per 64-byte
window, to keep the signed image within the existing flash headroom budget.
RNG must succeed and its output bytes must vary.

`hsm_ops` counts driver completions backed by a mailbox result, and `tokens`
counts polling results including key asset operations. `cmac`, `ctr`, `sha`,
and `rng` show successful driver completions by type. Expect zero HSM tokens
in NONE and CPU, a positive count in each HSM case, and all four counts
positive in MIX. Expect `hsm_errors=0 mismatches=0 hsm_timeouts=0`, and the
four I2S IRQ fields, recovery, underrun and LCD failure counters all zero.
`failed=1` means audio latched off, so the suite ends early and says `RESET
needed`. A mailbox timeout can also require reset. The suite continues to
report later cases after an HSM timeout but skips further HSM submissions.
If the 250 ms watchdog had to suspend the worker, later CPU rows have zero
slots and cannot serve as a control. The buffers stay reserved until reset
because a timed-out token could still access them.

`samples` counts confirmed 256-frame TX completions. `expected` uses the
actual timed interval, so one or two buffers of difference at the stop edge
are normal. A shortfall over three buffers fails the case. Review
`longest_us`, `slots`, `overruns`, `worker_us` and `idle_pct` together. CPU
and HSM each get an 8 ms busy interval in each 10 ms slot, so the load stays
active about 80% of the time. HSM operations run back to back inside the
interval; preparing the buffers and checking each answer count toward it.
`overruns` counts intervals that ran past their 10 ms slot. Compare `hsm_bytes`
per second with the SIV2 benchmark to judge how close this is to a real
update. The firmware reports
`cpu=unmatched` when measured worker CPU duty (`worker_pct`) differs from
the CPU control by more than five percentage points. After the run, `SYS MEM`
reports the `hsm_i2s` task's stack high-water mark.

| Verdict | Product implication |
| --- | --- |
| `CLEAN` | At this load and on this board, audio and checked HSM operations completed. Repeat before enabling audio during encrypted updates or TLS. Actual radio joins, OTA flash operations and TLS traffic have other load and timing paths. |
| `HSM_ONLY_FAULT` | The HSM case had a stream fault and matching NONE and CPU controls were clean. Keep HSM activity and audio separate while isolating the trigger. |
| `LOAD_FAULT` | The stream failed in a control case, or a clean pair of controls is unavailable. Use `none` and `cpu` to tell whether controls faulted, are missing or were unmatched. A matched CPU failure points to load or scheduling. |
| `HSM_FAULT` | A checked result failed, a driver or mailbox wait failed, or a full case lacked expected hardware completions. Retain the raw log and verify the HSM path before relying on this combination for authentication or updates. |

After saving the log, rebuild and flash the default image. This restores the
normal console and layout. Run `ASSET LIST` again if verifying pack retention.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
```

## Linked HSM paths

The app passes `CryptoKey_PLAINTEXT_HSM` for keyed operations. The opt-in map
uses the existing Wi-Fi secure-driver archive's hardware paths and has one
instrumented `HSMXXF3.obj`. Generated `CONFIG_HSMI2S_*` instances are separate
from PSA instances. The app does not call the key store, HUK, SPS or OTP APIs.

| Load | SDK path under `source/ti/drivers` | Linked public entry |
| --- | --- | --- |
| CMAC | `aescmac/AESCMACXXF3.c:795`, key load at `:1878` | `AESCMAC_oneStepSign` |
| CTR | `aesctr/AESCTRXXF3.c:367`, HSM submit at `:1483` | `AESCTR_oneStepEncrypt` |
| SHA | `sha2/SHA2XXF3HSM.c:821`, HSM submit at `:901` | `SHA2_hashData` |
| RNG | `rng/RNGXXF3HSM.c:435`, HSM submit at `:249` | `RNG_getRandomBits` |
| MIX | CMAC, CTR, RNG, plus `sha2/SHA2XXF3HSM.c:1090`, key load at `:1675` | `SHA2_hmac` |

`HSMXXF3_submitToken` calls the HSM DDK's
`HSMSAL_SubmitPhysicalToken`. The DDK passes the token to
`vex_PhysicalTokenExchange`, which writes the hardware mailbox.
The test counts results at `HSMXXF3_waitForResult`, before
cleanup or driver status translation. That ties the reported operations to
hardware responses once the board test runs.
