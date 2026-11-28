# Task DEMO1: LVGL demos on the board (build variable), plus `noaudio` playback

**Starting point:** latest commit (includes FS1, the live fan screen). You run in a git worktree and you're the only agent editing it. Read first: `AGENTS.md`, `docs/PLAN.md`, `config/lv_conf.h`, `platform/cc35xx/lvport.c`, `platform/cc35xx/asset_player.c`, `platform/cc35xx/av_player.c` (or wherever `av_player_play` lives), `firmware/cc35xx/makefile`, `firmware/cc35xx/app/main_app.c` (`BENCH INFO`), `tools/fw_audit.py`, `tools/memmap.py`, `docs/memory-map.md`, `sim/sim_main.c`, `third_party/lvgl/demos/` (read-only: `widgets`, `benchmark`, `stress`, `music`).

## Why

The owner wants the board to run LVGL's own demos in their 2026-11-29 demo, for the *feeling* of a smooth chip, not for the score. The owner allows trimming and modifying the demos, and using our optimized paths in them. They ship as firmware (in an OTA update later), so they're code in the image. The 16 MB flash replaces the 4 MB part soon (O1c). Until then the owner accepts build variables that switch sections off to make room.

## Deliverables

1. **`CC35_LVGL_DEMOS=1`** makefile variable (default 0) that builds the demos into the product image. They're never in the lite image.
   - Copy the demo sources you use from `third_party/lvgl/demos/` into `ui/lvdemos/` and adapt them there (MIT licence; keep the headers' copyright lines). `third_party/` stays untouched. The copies may include only `lvgl.h`, `ui/` headers and the C library (AGENTS rule 2).
   - Enable the fonts and widgets they need through `config/lv_conf.h` only under `SPI_TARGET_CC35 && CC35_LVGL_DEMOS`, or on the host. The default product's LVGL config must stay byte-identical when the variable is 0.
   - Demos, in priority order:
     1. `widgets` running its built-in slideshow (`lv_demo_widgets_start_slideshow`), adapted to 240×240;
     2. `benchmark`: its scenes looping, and a summary of its results printed only on request (`LV DEMO RESULT`), never per frame;
     3. `music` with auto-play, if it fits;
     4. `stress`, if it fits.
   - Drop or simplify scenes, images and fonts that don't fit, and say which. Each must keep moving with no input: the board has no touch.
2. **Console:** `LV SCENE widgets|benchmark|music|stress` starts one (only those built). `LV SCENE fan` returns to the live fan screen, and switching frees the previous demo's objects. The help line lists the built ones. `BENCH INFO` gains `lvgl_demos=widgets,benchmark,...`, or `lvgl_demos=0` when the variable is 0. The PC GUI (`docs/tasks/GUI1.md`) reads exactly this field.
3. **RAM:**
   - Report each demo's LVGL pool high-water (`LV STATS` `pool_high`) in the simulator at 240×240. Size `LV_MEM_SIZE` for the demo build from those numbers plus margin.
   - If DMEM can't hold the larger pool (the DMEM audit decides), propose the cheapest placement that passes and measure its fps cost in the simulator if you can (for example the LVGL pool in PSRAM, which the CPU reaches through the xSPI cache; host DMA never reads PSRAM, so draw buffers stay where they are).
   - The 16-bit DTCM DMA rule (AGENTS rule 7) still applies.
4. **Flash, the real limit today:** the build `CC35_SIV_OTA=1 CC35_LVGL_DEMOS=1` (with the other defaults: `CC35_MEDIA_PRIO=2`, `CC35_LZ4_FAST=2`) must link, sign and fit the 1,806,336 B vendor slot. The 64 KiB headroom floor is waived for this demo image, the same exception the SIV benchmark image already has.
   - Use `tools/memmap.py` to find what costs what.
   - If it doesn't fit, add **build variables that switch sections off**, default unchanged, and set them in a documented demo preset. Candidates: `CC35_XFLASH` (the SPI0 external-flash code becomes pointless once the 16 MB part is the main flash), bench-only consoles, trace, the `CC35_LZ4_FAST=0` baseline path.
   - Give a size table: each section's flash cost and what turning it off loses.
   - Add a single preset, for example `scripts/build-fw.ps1 -MakeVariables "CC35_DEMO=1"` expanding to the full set, so the owner builds the demo image with one command. Document it.
5. **`ASSET PLAY <id> [loops] [noaudio]`:** plays a video whose pack has an `_audio` entry without starting audio (for the "video + update" highlight). The rest of playback timing is unchanged. Add it to the help line and a host test if the player has one.
6. **Simulator:** `--scene widgets|benchmark|music|stress` renders the same adapted demos at 240×240, with a smoke test in `check.ps1` (runs N frames, no crash, pool high-water printed).
7. **Docs:**
   - `docs/firmware.md`: the demo variable, the preset, the console commands, the size table.
   - `docs/memory-map.md`: regenerated for the demo preset as an extra section.
   - `docs/software-limitations.md`, only if you work around SDK behaviour.

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. Don't edit `docs/ROADMAP.md` or the plan files at the repo root. AGENTS rule 9 (antivirus). The default product build (`CC35_LVGL_DEMOS=0`) must keep passing `fw_audit.py` with its current headroom (65,984 B after FS1, so 448 B spare; the signed image is unsigned + 6,700 B). `CC35_FAN_DIAG` (FS1) shows the pattern for a section switch.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes, including the demo simulator smoke tests and any player test
- [ ] Unsigned links with 0 project warnings: default product (audit passes, size unchanged or explained), the demo preset (fits the slot, arithmetic shown), `CC35_SIV_OTA=1`, lite B (`CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B`, must stay 1,331,804 B signed)
- [ ] `BENCH INFO` shows `lvgl_demos=` for both settings of the variable

## Final message format

1. Files changed
2. Design: which demos and what was trimmed, fonts, pool size and placement, the sections turned off and why
3. Numbers: flash per build, slot fit arithmetic, per-demo pool high-water, simulator fps if measured
4. Commands run with results
5. Board steps for the reviewer: exact build and console commands and what the panel should show for each demo
6. Risks, not verified
