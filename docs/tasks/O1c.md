# Task O1c: Full product with Wi-Fi OTA install on the 16 MB W25Q12PW main flash

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/PLAN.md`, `docs/siv-ota.md`, `docs/tasks/SIV2.md`, `docs/tasks/O1a.md`, `docs/tasks/O1b.md`, `docs/tasks/O1b2.md` and `O1b2-board-handoff.md`, `firmware/cc35xx/makefile` (`CC35_FLASH`, `CC35_OTA_LITE`, `OTA_LITE_VARIANT`, `CC35_DEMO`), `firmware/cc35xx/ota_lite/`, `firmware/siv_demo/`, `scripts/flash.ps1`, `scripts/flash-ota-lite.ps1`, `tools/fw_audit.py`, `tools/ota_lite_audit.py`, `tools/siv_pack.py`, `tools/siv_push.py`, `docs/memory-map.md`, `docs/software-limitations.md`, `docs/chip-limits.md`, and the Toolbox docs under `C:/ti/simplelink_wifi_toolbox_win_4_3_23/docs/html/WiFi-toolbox/` (flash types, the CLI guide, OTA/vendor-image layout).

## Why

On 2026-11-29 the owner replaces the LaunchPad's 4 MB IS25WJ032F main flash with a 16 MB Winbond **W25Q12PW** (1.8 V, listed in the Toolbox 4.3.23 flash-type table). They want to show a real Wi-Fi firmware update of the **full product**: LVGL UI, LVGL demos, video with audio and the live fan screen. Today only the lite image (`CC35_OTA_LITE=1`, 4 MB OTA layout) can install. The product SIV image only verifies (O1a), because two product slots don't fit in 4 MB. With 16 MB, two vendor slots of several MB each fit. The owner's limits: at most 8 MB of code, and 16 MB = 8 code + 8 data.

## Deliverables

1. **A 16 MB flash target**, as a build variable (for example `CC35_FLASH_MB=16`; the default stays the 4 MB part until the owner switches): flash type `W25Q12PW`, 16 MB, an OTA layout with two vendor slots. Size the slots from the Toolbox layout rules, about 6-7 MB each, within the 8 MB code limit. Keep the internal asset store (P2) and the TI bootloader and wireless firmware where the rules require; relocate them if needed, and document the new map.
2. **The product image installs over Wi-Fi:** `CC35_SIV_OTA=1` on the 16 MB target gets the same install, trial, accept and reject flow as the lite image (`/ota/install`, `/ota/accept`, `/ota/reject`, `/ota/reboot`, `/ota/status`, SIV2 chunk authentication before every write, same-major and rollback guards, fuse tables untouched). Reuse the lite code paths; don't fork them. Audio and LCD coexistence during the slot erase follows O1b2 (audio paused only for the erase).
3. **The demo preset on 16 MB** (`CC35_DEMO=1 CC35_FLASH_MB=16`, or one new preset): demos, video, audio, live fan, SIV install. It must build to a signed image that fits its slot with the 64 KiB headroom floor restored (it has room now).
4. **Update files:** a script or documented commands that build two versions (for example 0.3.0.0 and 0.4.0.0, same major) of the 16 MB demo image and wrap them with `tools/siv_pack.py --demo-key --chunk 4096`, plus a tampered copy, so the owner can show install, trial, accept and rollback.
5. **Flashing:** `scripts/flash.ps1` (or a new `scripts/flash-16mb.ps1`) does the first full-erase flash for the 16 MB layout with `--flash_type W25Q12PW` and the right PSRAM type (same `STACKED_PSRAM_AP_8M` unless the docs say otherwise). The 4 MB scripts keep working unchanged.
6. **`BENCH INFO`** gains `ota=verify|install` and `flash_mb=4|16`. The PC panel (`docs/tasks/GUI2.md`) shows Install when `ota=install`.
7. **Audits:**
   - `fw_audit.py` and `ota_lite_audit.py` accept the 16 MB layout only when it's selected, with the right flash type, slot sizes and headroom.
   - The 4 MB product and lite B are byte-identical to today: default product signed 1,740,576 B (or as at HEAD), lite B 1,331,804 B.
8. **Docs:**
   - `docs/siv-ota.md` gets a 16 MB section (layout, commands, board procedure).
   - `docs/memory-map.md` is regenerated for the 16 MB preset.
   - `docs/software-limitations.md` gets an entry for any Toolbox or SDK workaround.
   - `docs/chip-limits.md` gets an entry if the chip or SDK limits the layout.

## Boundaries

No git writes, no hardware, COM ports, flashing or network: the board gets its new flash on 2026-11-29, so produce dry-run commands only. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9 (antivirus). Run one build at a time. Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes
- [ ] Signed builds with 0 project warnings and their audits passing: the 16 MB demo preset (two versions plus the SIV files); the 4 MB default product and lite B unchanged
- [ ] Dry-run of the 16 MB flash command prints the exact Toolbox invocation

## Final message format

1. Files changed
2. The 16 MB layout (table: region, offset, size) and how it was derived
3. Numbers: image sizes, slot headroom
4. Commands run with results
5. Board procedure for the owner, step by step: first flash, then install, trial, accept and rollback over Wi-Fi, each with its expected output
6. Risks, not verified
