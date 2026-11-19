# FR1: Validate flash writes while the Wi-Fi radio runs

**Starting point:** latest commit (M1 done). Read first:

- `AGENTS.md`, `docs/PLAN.md` ("No flash writes while the radio runs")
- `docs/chip-limits.md` #3 (cache flush must mask interrupts) and #6
- doom_cc35 `docs/chip-limits.md` #1 and #7 (read-only)
- `docs/assets.md` "Handoff and boot ownership" (P2 store design)
- `platform/cc35xx/asset_flash_store.c` (XMEM open, layout check, the boot-only write window)
- `platform/cc35xx/wifi_xmem.c`, `wifi_hif.{c,h}` (HIF CPU bounce, `CC35_WIFI_BOUNCE_CPU`)
- `firmware/cc35xx/makefile` (how `hif.c` is compiled with its XMEM calls redirected)
- `platform/cc35xx/sys_stats.{c,h}`, `audio_i2s.h`, `lcd_console.c`, `web.c`
- SDK, read-only: `C:/ti/simplelink_wifi_sdk_10_20_00_39/source/ti/drivers/xmem/XMEMWFF3.c` and `flash/FlashWFF3.c`, `.../wifi_platform/cc35xx/plat/hif.c`, `examples/rtos/LP_EM_CC35X1ET/demos/ota_example/ota_server.c`

## Why

Both projects follow doom #7: never write flash after the first radio start, so every save needs a reset. **No failure was ever observed.** The rule came from reading the source: the flash driver and the stock HIF both use the MEMSS secure uDMA. Counter-evidence:

- TI's own OTA example calls `psa_fwu_write()` → `XMEMWFF3_write()` from the HTTPS data callback, with the radio up.
- `XMEMWFF3.c` serializes writes with one shared `writeMutex`.
- Our HIF build no longer uses XMEM at all (CPU bounce).

A TI contact (2026-11-19) said they used to fear this but don't now think it is a problem.

Reading the SDK shows a more concrete cost:

- `XMEMWFF3_erase` runs each sector erase inside `HwiP_disable()` (`XMEMWFF3.c:1321`), for tens of ms.
- Writes mask interrupts per 256-byte chunk (`XMEMWFF3.c:1036`).

So the experiment must measure two things: **data correctness**, and **what Wi-Fi, audio, LCD and UART suffer while interrupts are masked**.

## Goal

1. Add an opt-in build (`CC35_FLASH_RADIO_TEST=1`) with a background flash stress command.
2. Add a host tool that generates Wi-Fi traffic and records its health.
3. Add a build switch for the stock SDK HIF path.

The reviewer then runs a test matrix on board #2X and decides whether runtime flash writes are safe, and which workaround (if any) is needed. **Nothing changes in the default image:** with the flag at 0, the P2 guard and the boot-only write window stay exactly as they are.

## Boundaries

- No git writes. No hardware, COM ports, flashing, debug probe or network. Never open `secrets/`; tests use fake data.
- `third_party/lvgl/`, doom_cc35 and `C:/ti` are read-only.
- **Never touch flash outside the P2 vendor region** (physical `0x0db000`, `ASSET_STORE_REGION_BYTES`):
  - reuse the same layout check before opening;
  - open an XMEM handle limited to that region;
  - range-check every offset again in our code.
- Follow AGENTS.md rule 9 (antivirus): patch tool for edits, scripts via `-File`.

## Deliverables

### 1. Build switches (`firmware/cc35xx/makefile`)

- `CC35_FLASH_RADIO_TEST ?= 0` (0/1, validated like the other flags), passed as `-D`. It needs `CC35_WIFI=1` and errors otherwise.
- `CC35_WIFI_BOUNCE_CPU ?= 1` (0/1), passed as `-D` to `wifi_xmem.c`:
  - with 0, the existing diagnostic path calls the SDK `XMEMWFF3_read/write`, so HIF uses the secure uDMA as stock does;
  - keep the `HIFRead`/`HIFWrite` redirects in both settings;
  - print both values in the build banner and the boot line, so a board log identifies the variant.

### 2. Stress module (`platform/cc35xx/flash_stress.{c,h}`, compiled only with the flag)

**Portable core:** patterns, verification, statistics and the state machine go in a portable file (e.g. `common/flash_stress_core.{c,h}`) with an I/O vtable like `asset_store_io_t`, so it can be host-tested.

**Console commands:**

- `FLASH STRESS <passes> [sectors] [gap_ms] [chunk]`:
  - starts a dedicated low-priority task. Its stack/TCB go in DMEM; keep DMEM free ≥ 16 KiB and report the cost;
  - the console stays usable while it runs;
  - defaults: all sectors of the region, `gap_ms=0`, `chunk=256` (allowed: 256, 1024 or 4096 bytes per `XMEMWFF3_write` call).
- `FLASH STRESS READ <passes> [sectors]`: read-only. XMEM reads plus CRC of the current content, no erase or write. This tests runtime secure-uDMA reads, which a runtime store load would need.
- `FLASH STRESS STATUS`: progress plus the running statistics, on request.
- `FLASH STRESS STOP`: stops at the next sector boundary.
- Refuse to start while a stress is already running, or while a P2 SAVE/ERASE handoff is pending.

**First write invalidates the store.** The test overwrites the P2 store, so before its first erase it marks the store invalid and says so in the start line (`FLASH STRESS start ... store=invalidated`). After the test, `ASSET STORE` must report the store as absent or invalid, never as a corrupt pack. Read-only mode doesn't touch the store.

**Per pass and sector:**

1. Erase the 4 KiB sector.
2. Check that it reads back all `0xFF`.
3. Write a pattern derived from `(pass, sector, offset)`. It must differ between passes and sectors, so stale or misplaced data is detected.
4. Read the sector back through XMEM and compare.
5. After each full pass, re-read the whole region and compare again. This catches writes that land in the wrong sector.
6. Sleep `gap_ms` between sectors, with `vTaskDelay`, not a busy wait.

**Timing:**

- Time every XMEM call with a µs clock that keeps counting while interrupts are masked. The RTC/LFCLK counter used by `asset_flash_ms` or `wifi_hif_time_us` both work; say which one you used and its resolution.
- Each erase call and each write call is an upper bound on the time interrupts were masked.
- Keep count/avg/max, plus a small fixed histogram for erase and write calls (e.g. <1, 1–5, 5–20, 20–50, 50–100, 100–200, >200 ms).
- **No printf per sector.** Print only the start line, the DONE line, and STATUS on request.

**Deltas sampled at start and end** (use existing getters; add minimal read-only getters where missing):

- Wi-Fi: associated or not, disconnect count if available, HIF stats (`errors`, `secure_calls`, `ns_overlap`, reads/writes).
- Audio: `underruns`, `recoveries`, `errors`.
- LCD: SPI errors, frames.
- SYS: LVGL longest gap and missed refreshes.
- Console UART: RX overruns, if the driver exposes them.

**DONE line:** a single parseable `key=value` line, e.g.
`FLASH STRESS DONE mode=rw passes= sectors= bytes= verify_errors= xmem_errors= erase_avg_us= erase_max_us= write_avg_us= write_max_us= chunk= gap_ms= elapsed_ms= wifi_up_before= wifi_up_after= hif_errors= secure_calls= audio_underruns= lcd_spi_errors= lv_max_gap_ms= ...`
Document every field.

### 3. Traffic and health tool (`tools/radioload.py`, stdlib only)

- `radioload.py <ip> --duration S`. It runs concurrently, each part optional:
  - (a) an HTTP `GET /status` loop, recording latency count/avg/p95/max and failures/timeouts;
  - (b) an optional repeated pack `POST` (`--upload <pack>`) for maximum radio RX load, recording KB/s per upload and failures;
  - (c) an optional ICMP ping via the system `ping` command, recording loss and max RTT.
- Writes a CSV plus a one-line summary. Exit code ≠ 0 if the board stopped answering.
- It must not read `secrets/`; joining stays with `tools/wifi.py`.
- Host tests use fakes (no sockets, no subprocess).

### 4. Docs

`docs/flash-radio.md` (new) covers:

- the question, the SDK facts above (with file:line);
- the variant builds and the command reference;
- a test matrix table for the reviewer to fill.

**Test matrix rows, each run with Wi-Fi joined:**

1. Idle radio.
2. `/status` loop.
3. `/status` loop plus pack uploads.
4. Row 3 plus an `av_motion` A/V clip playing.
5. Row 3 with `gap_ms` = 20 and 100.
6. Row 3 with `chunk` = 4096.
7. READ mode under row 3.
8. All of the above on `CC35_WIFI_BOUNCE_CPU=0`.

Plus a final "verdict and workaround" section left for the reviewer. Mention the endurance budget: the vendor region sectors are rated about 100k erase cycles, so a 20-pass matrix is negligible. Add a `docs/firmware.md` pointer.

## Acceptance

- [ ] `scripts/build-fw.ps1` (default) builds, 0 warnings in our files, audits pass. The default image has no `FLASH STRESS` command, and its P2 behaviour is unchanged.
- [ ] These builds and audits pass, with DMEM free ≥ 16 KiB, each in its own build directory or sequentially (say which):
  - `-MakeVariables 'CC35_FLASH_RADIO_TEST=1'`
  - `-MakeVariables 'CC35_FLASH_RADIO_TEST=1 CC35_WIFI_BOUNCE_CPU=0'`
- [ ] `CC35_FLASH_RADIO_TEST=1 CC35_WIFI=0` fails with a clear makefile error.
- [ ] Host tests cover:
  - pattern uniqueness across pass/sector/offset;
  - verify catches a flipped bit, a stale previous-pass sector and a misplaced sector;
  - erased-check failure;
  - histogram edges, avg/max, STOP at a sector boundary;
  - refusal while running or while a handoff is pending;
  - store invalidated before the first erase;
  - offsets never leaving the region;
  - DONE line format;
  - `radioload.py` summary/CSV/exit code with fakes.
- [ ] `scripts/check.ps1` passes.

## Final message format

1. Files changed (one line each).
2. Design choices: task priority and stack, timer used, how the store is invalidated, how the region bound is enforced.
3. Memory: DMEM/DTCM/signed size of each variant vs default (`scripts/memmap.ps1`).
4. Exact board procedure for the reviewer, per matrix row: build/flash command, join, `radioload.py` command, console commands, the expected DONE line shape. Also how to restore a normal image and store afterwards.
5. Risks and open questions. For example: what the SDK does if an erase overlaps a HIF transfer in the stock variant, and anything in the SDK source suggesting the wireless core reads the shared flash at runtime.
