# Board day 1 results (2026-11-26)

Board #2X, XDS110 `LS4205DO`. Console is **COM8** on this PC (the handoff says COM17). Repo copied to `C:\dyson\spi_screen` (no OneDrive path). Image: signed 1,735,772 B, the 2026-11-25 21:11 demo-glue build, not rebuilt today.

## Flash

| Step | Result |
|---|---|
| `scripts/flash.ps1 -Serial LS4205DO` as shipped | FAIL before touching the board: Toolbox resolved the repo-relative paths in `build/fw/toolbox/tool_settings.json` against `toolbox-runtime\` ("programming_instructions ... couldn't be found"). |
| Workaround | Rewrote the generated `tool_settings.json` with absolute `C:/dyson/spi_screen/build/fw/toolbox/...` paths (original kept as `.orig`). `build-fw.ps1` regenerates the file, so this must be repeated after a rebuild, or fixed in the makefile/flash script. Not done. |
| Flash retry | PASS, rc=0, vendor image 1,735,772 B written. |
| Boot | PASS, console answers on COM8. Asset store was the small test pack (4 entries, `valid=0 restored=0`). |

## Step 0: app scene (owner at the board)

Reset returns the board to the old fan scene; `LV SCENE app` is needed after every reset.

| Check | Result |
|---|---|
| `LV SCENE app`, `APP` | PASS `state=watch`, clock advances. Owner sees a clock face. |
| BTN click, watch to fan | PASS `power_active=1` |
| BTN-1 taps in fan | PASS `fan_speed=4` |
| BTN-2 to video and back | PASS (placeholder screen, no video, as designed) `video_start=2 video_stop=2` (expected 1; the second is unexplained, maybe the long press in the video screen) |
| Hold BTN-2 over 600 ms | Event recorded `melody_on=1 melody_off=1`; nothing visible (hook only counts, no audio driver yet). Not isolated with a before/after run. |
| 15 s idle back to watch | PASS `power_watch=1` |
| `INPUT` | `btn_events=1`, `btn_accepted=33 btn_consumed=33 btn_dropped=0` |
| `LV STATS` in app scene (idle watch, 1 fps) | `fps=1.146 render_us=11274 errors=0 idle_pct=97` (not comparable with the fan references) |

Not done: `INPUT NAV SHORT` / `INPUT FUNC LONG`, boot-to-first-frame time, comparison with `spi_sim --scene app`.

## Step 1: D0 baseline (`tools/perfrun.py --port COM8 --duration 10`, data in `build/d0/perf/`)

| Check | Reference | Measured | Verdict |
|---|---|---|---|
| Fan sweep | idle about 33%, 56.7 fps | idle 34%, 56.8 fps, p95 19 ms, spi_errors 0 | PASS |
| Fan realistic | idle about 69%, 52 fps | idle 71%, 52.2 fps, p95 8 ms | PASS |
| `ASSET PLAY v_motion` | 30 fps, late 0 | achieved 29.999 fps, late=0, errors=0, decode avg 9.9 ms | PASS |
| `SYS MEM` | DMEM free about 36-41 KB, DTCM about 12-14 KB | DMEM static 479,573 / 520,752 (41,179 free), DTCM static 53,785 / 65,535 (11,750 free) | DTCM is just under the 12 KB reference; matches the build audit (11,750) |
| `AUDIO TONE 1000 1000` | underruns 0 | underruns=0 errors=0 recoveries=0 `completed=22272` | Counters clean. No DAC output heard or checked (PCM5100A wiring not confirmed). |
| Wi-Fi join | joined | NOT RUN: needs SSID and password from the owner | |

## Step 2: O0 SIV demo bring-up: NOT DONE, the demo image does not boot

The SIV demo has never run on any board (`docs/siv-ota.md`: every board check is "board pending"); this was its first attempt.

| Item | Result |
|---|---|
| `scripts/build-siv.ps1` for 1.0.0.0 / 1.1.0.0 / 1.2.0.0 | PASS, 0 warnings in our files (5 SDK warnings in `psa_fwu.c`). Needed `TICLANG_ARMCOMPILER=C:/ti/ti-cgt-armllvm_release` in the environment (the default `ti_cgt_arm_llvm_4.0.4.LTS` does not exist here) and `GMAKE=C:/ti/ccs2110/...`. |
| `scripts/flash-siv.ps1` | Needs `C:\python3` first on PATH, otherwise `audit_build.py` fails with a Python 2.7 syntax error ("Unsafe generated programming policy"). |
| Flash 1.0.0.0 | PASS rc=0, 78,988 B image written, no warnings in the Toolbox log. |
| Console | FAIL: 0 bytes on COM8 and COM9 after flash, reset (several times), power cycle and a 90 s listen. `SIV BOOT` is the first thing the code prints after `UART2_open`. |
| `flash-siv.ps1 -Debug` | FAIL: `Timeout occur while waiting for acknowledge from device before move to execution`. The same `-Debug` flash of the product image succeeds, and the unsigned debug action requests are byte-identical. |
| Compared with the product image | Same UART pins (5,6) and DMA channels (2,3), same linker vector placement and entry point (`resetISR`), same `cc35xx-conf.bin`. Different flash map (OTA: `FLASH_SIZE` 0x111000 vs 0x2FB000). Programming reports identical. |
| Cause | Unknown. Not investigated further (needs a code review or a debugger on the demo image). |
| Probe | `tools/ccs_probe.py` runs with CCS 2110 (`C:\ti\ccs2110\ccs\scripting\python\run.bat`). The first try timed out (script timeout 8 s, probably slow first start; unconfirmed). The second connected the XDS110 and ran the GEL scripts but got `Error -614` because the core was not in debug mode (it needs a Toolbox `-Debug` flash first). Not run successfully against a halted core. |

No SIV numbers exist (KAT, BENCH, chunk timing, erase time, stalls). The SIV2 handoff steps (verify, install, rollback, fuse compare) were not started. No fuse command was run.

## Step 3: O1 I2S under HSM load: PASS, 11/11 CLEAN

Opt-in image (`CC35_HSM_I2S_TEST=1`), Wi-Fi never started, `LV SCENE fan`, `HSMI2S STATUS` first gave `active=0 reset_needed=0`. `py -3 -B tools/hsmi2s.py --port COM8 --seconds 60 --out build/i2s1-board.log`, 60 s per case. Final line: `HSMI2S END cases=11 stopped=0 reset_needed=0 verdict=CLEAN`. No DAC connected: the verdicts come from the MCU's own TX counters, nobody listened.

| Load | Bytes | LCD | HSM ops | Tokens | Samples / expected | Underruns | Idle % | Verdict |
|---|---|---|---|---|---|---|---|---|
| NONE | 1024 | 0 | 0 | 0 | 2646016 / 2646044 | 0 | 98 | CLEAN |
| CPU | 1024 | 0 | 0 | 0 | 2645760 / 2646000 | 0 | 29 | CLEAN |
| CMAC | 1024 | 0 | 113959 | 455836 | 2646016 / 2646044 | 0 | 19 | CLEAN |
| CTR | 1024 | 0 | 114389 | 114389 | 2645760 / 2646000 | 0 | 19 | CLEAN |
| SHA | 1024 | 0 | 233001 | 233001 | 2645760 / 2646044 | 0 | 20 | CLEAN |
| RNG | 1024 | 0 | 137376 | 137376 | 2645760 / 2646044 | 0 | 19 | CLEAN |
| MIX | 1024 | 0 | 117653 | 294134 | 2645760 / 2646044 | 0 | 20 | CLEAN |
| MIX | 64 | 0 | 189411 | 473529 | 2645760 / 2646000 | 0 | 20 | CLEAN |
| MIX | 4096 | 0 | 54000 | 135000 | 2645760 / 2646000 | 0 | 19 | CLEAN |
| CPU | 1024 | 1 | 0 | 0 | 2646528 / 2646749 | 0 | 29 | CLEAN |
| MIX | 1024 | 1 | 115552 | 288880 | 2647040 / 2647102 | 0 | 19 | CLEAN |

Meaning for the plan: audio did not underrun while the HSM ran CMAC, CTR, SHA and RNG, also with fullscreen LCD DMA (last case). Longest single HSM operation 0.8 to 1.6 ms (`longest_us`). Scenario T2 (audio during a SIV verify) is not blocked by this test, but a real SIV verify was never run, so this covers the HSM primitives only.

The I2S image did not pass the build's own audit: signed 1,743,612 B in a 1,806,336 B slot leaves 62,724 B, under the 65,536 B floor in `tools/fw_audit.py` ("Signed app headroom below 64 KiB"). Owner approved flashing it anyway for the test only. The product image (1,735,772 B) has about 70,564 B headroom; the test code costs about 7.8 KB.

## Restore: product image back on the board

Reflashed the saved product image (1,735,772 B, from `build/fw-product-backup/`). One flash hung once while loading the wireless firmware image (killed, retried, rc=0). Console answers, `LV SCENE app` and `APP` work, `HSMI2S STATUS` is rejected as expected. The asset pack is the 4-entry built-in one (`src=builtin`); the demo packs under `build/demo/` were not loaded. Wi-Fi join was not run (needs a network from the owner).

## Wi-Fi (temporary open network `Stab_WPA3`, owner-provided, SSID name is a leftover, security is OPEN)

Credentials file `build/wifi-temp.json` (`{"ssid":"Stab_WPA3","password":"","security":"OPEN"}`), `py -3 -B tools/wifi.py --port COM8 --credentials build/wifi-temp.json join`. The product image (not the I2S image) was running.

| Check | Result |
|---|---|
| Join | PASS `WIFI UP ip=192.168.143.2 channel=6 reason=0`, `WIFI HIF errors=0`. Weak signal at first: RSSI -77 to -80 dBm. |
| PC reach | PC adapter was not on the network at first and dropped off twice; after the owner reconnected, ping 0% loss, 4 to 27 ms. |
| Upload at -77 to -80 dBm | FAIL: `packpush.py` of `demo_1p3mb.bin` ended after about 60 s with connection reset; the board had received 60,536 B, reported `WIFI DOWN reason=2`, and later rebooted (uptime 127 s, fresh-boot heap). Cause of the reboot unknown (the owner may have reset it; unconfirmed). |
| After the owner moved the router closer (RSSI -49 to -52 dBm) | PASS: `{"ok": true, "bytes": 1257377, "crc32": "35d53fe4", "entries": 3, "kb_s": 243}`, 9.6 s on the host (about 235 KB/s), `rx_failed=0`. `ASSET LIST` shows `src=psram valid=1 entries=3` (fan_static, fan_intro, fan_detail15). |
| Playback from the uploaded pack | `fan_intro`: 30.000 fps, late 0, decode avg 13.6 ms (max 15.7). `fan_detail15`: 14.999 fps (target 15), late 0, decode avg 24.7 ms (max 25.6). errors 0. |
| `ASSET VERIFY` | Printed `bytes=11260004 pack_crc=ed6fc12b entries=1 crc=ok`, which is not our 1,257,377 B pack. Not understood; not counted as a pass for the pack. |
| `perfrun --scenarios wifi-upload --duration 15` (fan sweep plus repeated uploads) | cpu_idle 27% (sweep baseline 34%), fps about 4 falling to 0.7 (1.03 over the window, baseline 56.8), spi_errors 0, `http_bytes` 7,545,078 in 15.5 s (about 490 KB/s, about six uploads), `tcpip_thread` 9.3% CPU. LVGL is paused while an upload is validated (`docs/assets.md`), so the fps drop is by design. Data in `build/d0/perf-wifi/`. |

The pack is held only in PSRAM (`src=psram`): `ASSET SAVE` was not run, so a power cycle loses it.

### Blank screen after the Wi-Fi upload runs (open, cause unknown)

After the pack uploads and the `wifi-upload` perfrun scenario, the owner reported a blank screen. At that moment the firmware reported a healthy display: `LV STATS scene=fan fps=56.6 errors=0`, `LCD TIMEOUTS count=0`, `LCD DMA STATUS failed=0 unexpected=0`. `LCD INIT` (reports `LCD OK 240x240 ... actual_hz=40000000`) followed by `LV RESUME` brought the fan scene back. The backlight is tied to 3V3 (`docs/PLAN.md`), so it is not a backlight control issue. Not known: whether the uploads, the router move (a cable bump is possible), or something else blanked the panel, and nothing in the firmware counters detects this state. Owner priority: the display matters more than the Wi-Fi link, and the Wi-Fi side may be throttled if needed. Nothing was changed in the firmware for this.

## Doc and tooling findings

- Console is COM8 on this PC, not COM17.
- `build/fw/toolbox/tool_settings.json` has repo-relative paths and `flash.ps1` fails ("programming_instructions ... couldn't be found" under `toolbox-runtime\`). Every build-fw run regenerates it. Workaround: rewrite to absolute paths. Needs a real fix in the makefile or `flash.ps1`.
- `ccs2100` and `ti_cgt_arm_llvm_4.0.4.LTS` defaults in `paths.mk`, `build-siv.ps1` and the docs do not exist on this PC (here: `ccs2110`, `ti-cgt-armllvm_release`).
- `build-fw.ps1` / `flash-siv.ps1` need `C:\python3` on PATH before Python 2.7.
- `build/fw` is shared by all firmware variants; the I2S build overwrites the signed product image (backed up to `build/fw-product-backup/`).
- The I2S test image fails the 64 KiB headroom audit by 2.8 KB.

## Not done

`ASSET SAVE` of the uploaded pack, `INPUT NAV SHORT` / `INPUT FUNC LONG`, isolated long-press check, boot-to-first-frame time, comparison with `spi_sim --scene app`, loading the demo asset pack, a successful probe session.

## Day 2 (2026-11-27, owner's home PC, COM17): SIV demo boots and updates

Board #2X, XDS110 `LS4205DO`, console COM17. Two separate causes behind day 1's two effects, then the first SIV board run.

### Cause 1: stale flash after a layout change (software-limitations #19)

| Step | Result |
|---|---|
| 0.0.2.0, demo code with the product's non-OTA layout (`SIV_DEBUG_NO_OTA=1`), plain flash | PASS: `SIV ECHO`, `SIV INFO version=0.0.2.0 hsm=ready` |
| 0.0.3.0, OTA layout + DTCM/PSRAM breadcrumbs and CRAM fault handlers (`SIV_DEBUG_CFLAGS=-DSIV_DEBUG_TRACE`), plain flash | silent; Toolbox `debug` (no reprogram) + `tools/ccs_peek.py`: DTCM `0x2000FE00` random, no magic. `main` never ran. |
| Control: same image started by debug, runs to stage 7, debug restart, peek | DTCM `53495644 00000002 00000007 00000000 ...`, PSRAM copy identical: breadcrumbs survive a debug restart |
| Boot sectors decoded | non-OTA: WSOC primary `0x068FFC`; OTA: BL2 slot 2 `0x068FFC`, WSOC `0x0CEFFC`/`0x140FFC`, vendor slot 2 `0x2EEFFC` |
| `full_flash_erase --enable_ota`, then plain flash of the unchanged 0.0.3.0 | PASS: answers `SIV ECHO`/`SIV INFO` |

### Cause 2: major version 1 (software-limitations #20)

| Step | Result |
|---|---|
| 1.0.0.0 plain flash over 0.0.3.0 | silent |
| `full_flash_erase`, 1.0.0.0 plain flash | silent |
| `get_fuse_data` after that (`build/siv/fuses-after-1.0.0.0.txt`) | every rollback counter 0 (vendor_image 1/2, WSOC, TI BL, vendor SBL), same as the day 1 baseline |
| 0.1.0.0 plain flash | PASS |

### Third bug: UART timeouts 1,000× too short (software-limitations #21, fixed)

`SIV UPDATE VERIFY` failed on frame 0: `read_status=-13 received=0 uart_ms=14`. `SIV TICK` (debug build): `delay_ticks=1000 delay_us=999065 read_status=-13 read_us=1017 tick_us=1`. Fixed in `siv_app_read()`.

### SIV2 on the board (images 0.1.0.0 → 0.2.0.0, fix included)

| Check | Result |
|---|---|
| `SIV STATUS` after flash | slot 4 `UPDATED` running 0.1.0.0, slot 5 `FAILED` (normal on erased flash), `accept=no reason=no_trial` |
| `SIV KAT` | PASS `kat=rfc_a1,rfc_a2,ad_cases,round_trip,tamper,interleave,abort backends=hsm,software` |
| `SIV BENCH` siv2 rows (`us_per_chunk`, decrypt+verify incl. both key loads) | HSM 4 KiB 3,509, 8 KiB 4,210, 16 KiB 5,616 (≈2.9 MB/s); software 48,177 / 95,168 / 189,149. 54 DATA lines, `SIV BENCH OK` (full log `build/siv-board-bench.txt`) |
| `siv_send.py --verify` (79,228 B container, 5 × 16 KiB) | PASS `chunks=5 bytes=79084 uart_ms=7655 crypto_ms=32 flash_ms=0 slowest_ms=6 start_ms=0` (≈97 s/MB on the wire) |
| `siv_send.py --install` | PASS `uart_ms=7660 crypto_ms=32 flash_ms=6957 slowest_ms=6895 start_ms=6870`; slot 5 `STAGED` |
| `SIV REBOOT` | `SIV BOOT version=0.2.0.0`; slot 5 `TRIAL` running, slot 4 primary 0.1.0.0, `accept=yes reason=ready` |
| `SIV REJECT`, `SIV REBOOT` | `SIV BOOT version=0.1.0.0`; slot 4 running, slot 5 `FAILED` |
| Install of a container with chunk 1 `C` flipped | `SIV UPDATE FAIL reason=tag` after 1 chunk (`start_ms=6844`); cancel+clean left slot 5 `READY` |
| Good install again | PASS, `start_ms=0` (slot already clean), slot 5 `STAGED`; `SIV REJECT` → `no_trial` (reject applies to trials only) |

### Accept, both slots, fuses, negative cases

| Check | Result |
|---|---|
| `get_fuse_data` before accept (`build/siv/fuses-before-accept.txt`) | all 22 rollback lines 0 |
| Fuse read resets the board while 0.2.0.0 is `STAGED` | slot 5 becomes `FAILED` (staged image dropped, as TI documents) |
| Reinstall 0.2.0.0, `SIV REBOOT`, `SIV ACCEPT`, `SIV REBOOT` | `SIV BOOT version=0.2.0.0`; slot 5 `UPDATED` primary running, slot 4 `FAILED` |
| `get_fuse_data` after accept | **all 231 table lines identical** to the baseline |
| Reset (by the fuse read) | 0.2.0.0 still primary |
| 0.3.0.0 into old slot 4: install (`start_ms=6895`), trial, accept, reboot | slot 4 `UPDATED` primary running 0.3.0.0, slot 5 `FAILED`; fuse tables identical again (`fuses-after-accept-2.txt`) |
| `--verify --corrupt-chunk 0` (0.4.0.0) | recovered, `SIV UPDATE OK` |
| bad-first, bad-header, reordered (install) | `reason=tag`, `chunks=0 start_ms=0`, nothing staged |
| bad-later, spliced (chunk 1 from a second encryption) | `reason=tag` after 1 chunk, cancel+clean, slot 5 `READY` |
| truncated, no-final, duplicate, extended | host parser refuses (`invalid SIV2 header or file size`) |
| header version 0.4.0.1 / cross-major 1.0.0.0 / older 0.2.0.0 | `ad_version` / `otp_major` / `downgrade`, before start |
| `--stop-after 1` | board `reason=timeout` at 191.7 s (`uart_ms=186639`), slot 5 `READY`, 0.3.0.0 primary, no reboot pending |
| USB power cycle of the committed 0.3.0.0 (COM17 gone 5.2 s) | PASS: `SIV BOOT version=0.3.0.0`, `SIV HSM OK`, slot 4 `UPDATED` primary running, slot 5 `READY` |

Waived by the owner (2026-11-27): reset button during a trial, power loss during install. Board left on 0.3.0.0 (slot 4 primary), SIV flash map; the product image needs `full_flash_erase` (no `--enable_ota`) before `scripts/flash.ps1`.

## Day 2: O1a, SIV verify over Wi-Fi in the product image (2026-11-27)

Image `CC35_SIV_OTA=1`, signed 1,744,720 B (3,920 B under the 64 KiB headroom floor, flashed as a test image), network `Tira` (RSSI -20 dBm). Container: the product image itself, 4 KiB chunks, 1,751,600 B (426 chunks). `tools/siv_push.py 10.100.102.28 build/o1a/product.siv --verify [--rate N]`; raw lines `build/o1a-matrix.txt`.

| Load | Cap | KB/s | ms total | ms crypto | slowest chunk | Notes |
|---|---:|---:|---:|---:|---:|---|
| idle | none | 321 | 5,424 | 3,994 | 28.0 ms | first run 325 KB/s, 5,357 ms |
| idle | 250 | 246 | 7,069 | 3,788 | 27.0 ms | |
| idle | 125 | 124 | 14,012 | 3,453 | 24.3 ms | |
| `AUDIO TONE 1000 60000` | none | 290 | 6,001 | 4,559 | 35.0 ms | underruns 0, errors 0, min_ring 2 |
| audio | 250 | 242 | 7,199 | 4,185 | 29.6 ms | underruns 0 |
| audio | 125 | 124 | 14,011 | 3,993 | 27.1 ms | underruns 0 |
| `LV DEMO sweep` (fan) | none | 322 | 5,412 | 4,190 | 28.7 ms | 33.7 fps, LCD timeouts 0 |
| sweep | 250 | 245 | 7,095 | 3,761 | 28.3 ms | 37.2 fps |
| sweep | 125 | 124 | 14,011 | 3,560 | 25.1 ms | 46.6 fps (sweep baseline about 56.7) |

Crypto is about 9-10 ms per 4 KiB chunk here (3.5 ms in the standalone demo's bench): the HSM path, not Wi-Fi, limits the uncapped rate. The cap is accurate (246/250, 124/125). Verify only: no flash writes yet, so the erase/write effect on audio is still open (O1b2).

## Day 2: O1b2, firmware update over Wi-Fi on the lite image (2026-11-27)

Lite variant B (`CC35_OTA_LITE=1 CC35_SIV_OTA=1`), signed 1,331,832 B, O1b layout (vendor slots 1,556,480 B), images built in the O1b2 worktree from the merged source. Erase and programming with the staged Toolbox (`scripts/flash-ota-lite.ps1`, absolute settings paths). Network `Tira`, RSSI -20 dBm. Containers 4 KiB chunks, 1,337,112 B (326 chunks). Raw output `build/o1b2-install-cap*.txt`.

| Check | Result |
|---|---|
| Boot 0.1.0.0 | `SYS VERSION 0.1.0.0`, LCD status screen |
| `WIFI SAVE`, reboot | `WIFI PROFILE saved`, `WIFI joining saved profile`, `WIFI UP` 7 s after boot |
| Fuse baseline (`build/o1b2-fuses-before.txt`) | 231 table lines, every rollback counter 0 |
| `--status` | slot 1 `UPDATED` running 0.1.0.0, slot 2 `FAILED`, `no_trial` |

| Cap KB/s | ms total | Erase (`ms_start`) | Data KB/s | Max write | Audio (`AUDIO TONE 1000 60000`) |
|---:|---:|---:|---:|---:|---|
| none | 14,686 | 9,763 | 270 | 32,880 µs | **underruns 1**, min_ring 1, resumed after the erase |
| 250 | 15,675 | 9,777 | 225 | 34,089 µs | underruns 0, min_ring 2 |
| 125 | 20,475 | 9,767 | 124 | 25,066 µs | underruns 0, min_ring 2 |

(An earlier uncapped run without tone: 14,211 ms, data 298 KB/s, max write 25,222 µs.) Status during each run: `erasing` about 10 s, then `writing n%`, then `staged`. Every install ended with slot 2 `STAGED`.

| Check | Result |
|---|---|
| `--reboot` after install | `OTA TRIAL version=0.2.0.0`, saved-profile rejoin, slot 2 `TRIAL` running, `accept=true` |
| `--reject`, `--reboot` (twice) | back to 0.1.0.0, slot 2 `FAILED` (reusable) |
| `--accept`, `--reboot` | slot 2 `UPDATED` primary running 0.2.0.0, slot 1 `FAILED` |
| Fuses after accept (`build/o1b2-fuses-after.txt`) | **231 lines identical** to the baseline |
| 0.3.0.0 into slot 1 (cap 250), reboot, reject, reboot | slot 1 `TRIAL` → `FAILED`; 0.2.0.0 primary again |
| Container with chunk 5 `C` flipped | `reason=tag` after 5 chunks, slot 1 cleaned to `READY`, nothing staged |

Meaning: Wi-Fi OTA works end to end on 4 MB. Throttling to 250 KB/s (2 Mbit/s, twice the 1 Mbit/s requirement) keeps audio clean; uncapped writes underran once. Not run: power cycle of the committed image, Wi-Fi drop mid-transfer, the remaining negative cases. Board left on lite 0.2.0.0 (slot 2 primary, slot 1 `READY`), Wi-Fi profile saved.
