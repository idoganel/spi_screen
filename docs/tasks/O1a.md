# Task O1a: SIV2 firmware update over Wi-Fi in the product image (verify only)

**Starting point:** latest commit. You run in a git worktree; you're the only agent editing it. Another agent works on task O1b at the same time (build files for a lite image and a flash layout; see "Shared files"). Read first:

- `AGENTS.md`, `docs/siv-ota.md`, `docs/tasks/SIV2.md`, `docs/board-day1-results.md` section "Day 2" (the SIV demo on the board, measured numbers)
- `docs/software-limitations.md` #16, #19, #20, #21 (#21: UART2/SemaphoreP timeouts are ClockP ticks of 1 µs)
- `docs/chip-limits.md` #1, #3, #5, #6, #7, #11, `docs/flash-radio.md` (board results: uploads during flash stress), `docs/audio.md`, `docs/wifi.md`
- `firmware/siv_demo/` (all of it: `core/`, `siv_hsm.c`, `app/siv_app.c`, `prepare_build.py`, `makefile`), `tools/siv_pack.py`, `tools/siv_send.py`
- `platform/cc35xx/web.c`, `asset_player.c` (HTTP header parser `asset_http_headers`, `POST /pack` flow), `wifi.c`, `audio_i2s.c`, `hsm_i2s_test.c` (HSM drivers already linked into the Wi-Fi image), `firmware/cc35xx/makefile`, `configure-wifi.ps1`, `tools/packpush.py`, `tools/fw_audit.py`

## Why

SIV2 works on board #2X over UART (2026-11-27: KAT, verify, install, trial, accept in both slots with unchanged fuses, all negative cases). The product needs it over Wi-Fi. The minimum required update speed is about **1 Mbit/s (125 KB/s)**, so the link may be throttled when that helps audio or the display. The owner shows progress on Sunday 2026-11-29.

This task proves the Wi-Fi path without writing flash: the product image keeps its normal (non-OTA) layout, so there is no second slot. Install, trial and accept follow in a later task on the lite image (O1b) and the 16 MB flash.

## Boundaries

- No git writes, hardware, COM ports, flashing, probe or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS.md rule 9 (antivirus). `.syscfg` files only through build-time generated copies (as `configure-wifi.ps1` does), never edited by hand.
- **Opt-in:** `CC35_SIV_OTA ?= 0`, validated like the other flags. With 0 the default image must not change: same source list and linked symbols (compare `memmap` before/after and the symbol list, as I2S1 did).
- **No flash writes in this task:** verify mode only. The update engine's verify mode makes no FWU calls; keep it that way and prove it in a test. Don't link `psa_fwu` into the product.
- The SIV demo (`firmware/siv_demo`, `scripts/build-siv.ps1`) must keep building and behaving the same; its tests stay unchanged and green.
- Public demo key only (RFC 5297 test key, as the demo). No HUK, protected storage or fuse call.
- Don't edit `docs/ROADMAP.md`, `ui/`, `sim/`, `config/`.

## Shared files

O1b edits `firmware/cc35xx/makefile` (a `CC35_OTA_LITE` block), `firmware/cc35xx/configure-wifi.ps1` or a new layout script, and `scripts/build-fw.ps1`. Put your makefile changes in **one block** guarded by `CC35_SIV_OTA` next to the existing `CC35_HSM_I2S_TEST` block, and say exactly which lines you added in other shared files.

## Deliverables

### 1. Shared SIV code

Make the portable SIV code (`core/siv*.c`: primitives, container, update engine, software backend, link if needed) and the HSM backend usable by both the demo and the product, without copies. Either keep the files where they are and compile them from the product makefile, or move them (portable to `common/`, HSM backend to `platform/cc35xx/`) and update the demo's makefile and tests. Justify the choice.

### 2. Board: `POST /ota/verify` and the OTA console

- `POST /ota/verify[?rate=<KB/s>]` on the existing HTTP server: body = a SIV2 container, exactly `Content-Length` bytes. The board parses the 64-byte header, then feeds each chunk (`V(16) || C`) to the engine in **verify mode** as soon as it is complete. TCP segments split anywhere, so collect into the chunk buffer across `recv` calls.
- **Chunk size 4,096 bytes** for the product. The packer already supports `--chunk 4096`; reject other sizes in the product with `reason=chunk` (the demo keeps 4/8/16 KiB). All buffers the HSM touches in DMEM, 4-byte aligned. Target: at most **20 KB extra DMEM** in total for SIV, including any bigger task stack. The product has about 41 KB free; report the exact number.
- **Rate cap:** a board-side limit in KB/s (query `rate=`, console `OTA RATE <KB/s|0>`, 0 = uncapped, default 0). Implement it by pacing `recv` (token bucket on the RTC microsecond counter, `vTaskDelay` between reads), so TCP backpressure slows the sender. Keep the pacing logic portable and tested.
- Run the transfer in its own task or the HTTP task, with a stack sized from measurement. A transfer must not block the console, LVGL or audio. Refuse with `409` while another OTA, a `POST /pack` or video playback runs, or while Wi-Fi isn't joined.
- Reply JSON: `ok`, `reason`, `chunks`, `bytes`, `ms_total`, `ms_recv`, `ms_crypto`, `slowest_chunk_us`, `kb_s`, `rate_cap`. Same numbers on the console as one `OTA DATA verify ...` line (no prints in the per-chunk path).
- Console: `OTA STATUS` (last result, in progress or not, rate cap, DMEM used), `OTA RATE`.
- Any failure (tag, header, size, timeout of 10 s without data, client disconnect) wipes the buffer and ends the session; the next request starts clean. Use ClockP-tick timeouts correctly (software-limitations #21).

### 3. Host tool `tools/siv_push.py`

`siv_push.py <IP> <file.siv> --verify [--rate KB/s]`: streams the file from disk (no full load), prints progress and the JSON result. `--dry-run`, and fake-server tests like `packpush.py`'s. No network access without an explicit IP.

### 4. Tests (part of `check.ps1`)

- Stream splitter: the same container fed in random segment sizes (1 byte to 3 chunks, 1,000 seeds) gives the same chunks and result as a whole-chunk feed; every truncation and an extra trailing byte fail cleanly.
- Verify mode makes zero FWU calls (fake FWU that fails the test on any call).
- Rate limiter: long-run average within 5% of the cap at 125, 250 and 1,000 KB/s with a fake clock; uncapped never sleeps; wraparound of the microsecond counter.
- All SIV2 corruption cases of `tests/fw/test_siv*` through the new path at 4 KiB.
- `siv_push.py` against a fake server: success, 409, 413, early close, `--rate` passed through.

### 5. Docs

- `docs/siv-ota.md`: Wi-Fi section (flow, chunk size, DMEM numbers, rate cap, what is and isn't verified).
- `docs/tasks/O1a-board-handoff.md` (Claude runs it on board #2X, COM17, product image): build and flash commands; Wi-Fi join (`tools/wifi.py`); then `siv_push.py --verify` of a 4 KiB container of the product image itself and of the SIV demo image, **uncapped, 250 and 125 KB/s**, each three times:
  1. idle,
  2. with `LV DEMO sweep` running (report fps and `LCD TIMEOUTS`),
  3. with `AUDIO TONE` running (report underruns from `AUDIO STATUS`; DAC optional).
  Plus the negative cases (bad tag, header, truncated, wrong chunk size, second request while one runs). Expected output and a results table to fill in. Restoring: the product image stays; note that the board currently has the SIV demo's OTA layout, so `full_flash_erase` **without** `--enable_ota` comes first (software-limitations #19).

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes with the new tests; SIV demo tests unchanged
- [ ] `scripts/build-fw.ps1` (default) unchanged apart from the build ID (evidence)
- [ ] `scripts/build-fw.ps1 -MakeVariables CC35_SIV_OTA=1` passes, 0 warnings in our files; image, DMEM, DTCM against the default; signed-image headroom against the 64 KiB floor of `fw_audit.py`. If it's under the floor, don't lower the floor: report it and propose what the OTA build can drop (for example the built-in `.asset_flash` pack, 62 KB, since packs arrive over Wi-Fi).
- [ ] `scripts/build-siv.ps1 -Version 0.1.0.0` still passes
- [ ] Leave `build/fw` holding the `CC35_SIV_OTA=1` image, and say so

## Final message format

1. Files added, changed, moved
2. Design choices and deviations (shared-code layout, task/stack, rate limiter)
3. Numbers: image, DMEM, DTCM, headroom against default; test count
4. Commands run with results
5. Board commands in order with expected output (or point to the handoff)
6. Risks, not verified, follow-ups (what O1b/O1c need from this)
