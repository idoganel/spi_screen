# Task O1b: Lite OTA image and a 4 MB OTA flash layout that fits it (build spike)

**Starting point:** latest commit. You run in a git worktree; you're the only agent editing it. Another agent works on task O1a at the same time (SIV over Wi-Fi in the product, flag `CC35_SIV_OTA`). Read first:

- `AGENTS.md`, `docs/siv-ota.md`, `docs/board-day1-results.md` section "Day 2", `docs/software-limitations.md` #13, #14, #16, #19, #20, `docs/memory-map.md`
- `firmware/cc35xx/makefile`, `configure-wifi.ps1`, `cc35xx_freertos.cmd`, `spi_screen.syscfg`, `app/main_app.c`, `scripts/build-fw.ps1`, `tools/fw_audit.py`, `tools/memmap.py`
- `firmware/siv_demo/siv_demo.syscfg`, `prepare_build.py`, `audit_build.py` (how the demo generates an OTA syscfg and audits the flash map)
- Toolbox, read-only: `C:/ti/simplelink_wifi_toolbox_win_4_3_23/source/ti/memoryconfig/.meta/MemoryConfigurator/Mem_cfg.syscfg.js` (slot sizes: `ti_btl2_slot1_size_kb` default 400, min 24; `wsoc_code_slot1_size_kb` default 450, min 256; slot 2 copies follow slot 1 when `ota = true`), `memory.configurator.linker.cmd.toolbox.xdt`, `ti_flash_map_config.c.xdt`

## Why

Firmware OTA needs two vendor slots. On the 4 MB IS25WJ032F with TI's default OTA layout, each vendor slot holds 1,114,132 bytes of signed image. The product image is 1,735,772 bytes, and its Wi-Fi stack alone is 1,067,850 bytes (hostap 437 KB, mbedtls 353 KB, wifi_stack 134 KB, lwip 90 KB). The owner replaces the flash with a 16 MB W25Q12PW on Sunday 2026-11-29, but wants a working Wi-Fi OTA demo before that, using a smaller image.

Measured on board #2X: the TI bootloader image is 140,904 bytes (400 KB slot) and the wireless firmware 175,616 bytes (450 KB slot); the OTA layout keeps two of each. Shrinking those slots should grow each vendor slot by roughly 430 KB. This task builds the image and the layout and proves the numbers. It does not flash anything; Claude does that.

## Boundaries

- No git writes, hardware, COM ports, flashing, probe or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS.md rule 9. `.syscfg` changes only in build-time generated copies, as `configure-wifi.ps1` and the SIV demo's `prepare_build.py` do.
- **Opt-in:** `CC35_OTA_LITE ?= 0`, validated like the other flags. With 0 the default build must not change (same source list, symbols and generated SysConfig; show the evidence).
- Rollback stays off (`*_rollback_enabled = false`), activation `sdk_example_key`, vendor version **major 0** (software-limitations #20). No fuse or OTP change, no HUK or protected storage.
- Don't touch the SIV code, `web.c`, `platform/cc35xx/wifi*.c` beyond what the lite build needs to compile; O1a works there. Don't edit `docs/ROADMAP.md`, `ui/`, `sim/`, `config/`.

## Shared files

O1a adds a `CC35_SIV_OTA` block to `firmware/cc35xx/makefile`. Put yours in **one block** guarded by `CC35_OTA_LITE`, and list exactly which lines you add to `configure-wifi.ps1`, `scripts/build-fw.ps1` or other shared files. Later the two flags are combined (`CC35_OTA_LITE=1 CC35_SIV_OTA=1`): design for that.

## Deliverables

### 1. Lite image (`CC35_OTA_LITE=1`)

- Wi-Fi (station join, saved credentials, HTTP server), console, audio driver, LCD driver and a **small status screen**, without the full UI, the built-in asset pack, benchmarks or test-only modules. Build two variants and report both sizes:
  - **A:** no LVGL at all; the screen shows text through the existing LCD console path, or nothing.
  - **B:** LVGL with one small screen (version, Wi-Fi state, an OTA progress bar), no large fonts or images.
- Size target: signed image at most the new vendor slot minus 64 KiB headroom, with room left for the SIV code from O1a (assume 30 KB).
- Boot banner and `SYS VERSION` (or the existing equivalent) print the image version, so two lite images are told apart after an update.

### 2. 4 MB OTA layout for the lite image

- Generated syscfg copy with `memory.ota = true` and smaller TI bootloader and wireless-firmware slots: start from 160 KB and 256 KB (the measured images plus margin). Justify the margins, check every Mem_cfg minimum and validation rule, and keep TI's sector alignment.
- Report from the generated files (`ti_flash_map_config.*`, `ti_build_linker.cmd.toolbox`, `boot_sector_image.bin` decoded as in software-limitations #19, Toolbox `flash_disc_param_*`): every slot's start and size, the vendor slot size, NVS and key storage, and what changed against TI's default 4 MB OTA layout. Where the generated files disagree with each other or with Mem_cfg, say so.
- The audit (`fw_audit.py` or a lite-specific audit) checks: OTA on, two equal vendor slots, slot sizes as intended, image fits with headroom, rollback flags off, major version 0, nothing in PSRAM that the update path needs.
- Wi-Fi credentials storage and anything else that used the product's non-OTA regions (the internal asset store uses `vendor_specific`, 1,280 KB in the product): say where it lives in the new layout, or that the lite image doesn't use it.

### 3. Build and flash scripts

- `scripts/build-fw.ps1 -MakeVariables "CC35_OTA_LITE=1 VERSION=0.1.0.0"` (or an equivalent version input) builds a lite image with that vendor version; two versions can be built side by side without overwriting each other (separate build directories, as `build/siv/<version>/`).
- A flash script or `flash.ps1` option for the lite build with `-DryRun`. It prints, and documents in the handoff, the required `full_flash_erase --enable_ota` before the first flash of the new layout (software-limitations #19).

### 4. Docs

- `docs/tasks/O1b-board-handoff.md`: erase, flash lite 0.1.0.0, expected boot output, Wi-Fi join, how to go back to the product image (`full_flash_erase` without `--enable_ota`, then `scripts/flash.ps1`).
- `docs/memory-map.md`: a lite section with the layout table (generated tables of the default image stay as they are).
- If the layout needs a workaround of TI behaviour, add it to `docs/software-limitations.md`.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes
- [ ] Default `scripts/build-fw.ps1` unchanged apart from the build ID (evidence)
- [ ] Lite variants A and B build with 0 warnings in our files; sizes, DMEM, DTCM; vendor slot size and headroom for each
- [ ] Two lite versions (0.1.0.0 and 0.2.0.0) build side by side; flash dry run prints the expected commands
- [ ] If the smaller slots are rejected anywhere in SysConfig or the Toolbox, report the exact message and the smallest sizes that pass. Don't work around signing or rollback settings.

## Final message format

1. Files added or changed (and exact lines in shared files)
2. Design choices: what the lite image keeps and drops, slot sizes and margins
3. Layout table: every region, default 4 MB OTA vs new
4. Numbers: variants A and B, image, DMEM, DTCM, headroom
5. Commands run with results
6. Board commands in order with expected output
7. Risks (TI-untested layout, BL2 behaviour), not verified, follow-ups for combining with O1a
