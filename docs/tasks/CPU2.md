# CPU2: build the CPU1 fixes (each one separable)

## Starting point

- Latest commit on `master`. Read `AGENTS.md` (all rules), then [docs/cpu-audit.md](../cpu-audit.md): the findings, their file/line references and the proposed fixes, risks and tests. Also read [CPU1-board-handoff.md](CPU1-board-handoff.md), which measures the baseline on the board while you work.
- Read-only references: `C:/Users/ido42/Documents/Repos/doom_cc35/`, everything under `C:/ti/`, `third_party/lvgl/`.

## Boundaries

- No git writes. No hardware, COM ports, flashing, debug probe or network. Never open any `secrets/` folder.
- Don't change the firmware version, signing, partition layout, the SIV2 wire format, the pack format, or `tools/cpu_bench.py`.
- Don't touch C6 (flash page merge), C12 or C13.
- `AGENTS.md` rule 7 (chip memory rules) applies to every buffer you add or move: no DMA from PSRAM or flash, no 16-bit SPI DMA from DTCM, the DMEM floor in `docs/memory-map.md`.
- Rule 9 (antivirus): use the patch tool for edits, no large inline PowerShell, never copy or rename an executable and run the copy.

## Goal

Implement the CPU1 fixes below so the board agent can measure each against the baseline. **Each group must be separable:** the reviewer will commit every group as its own commit and merge only the groups the board shows are worth it. So a group must build and pass its tests with any subset of the other groups applied. Where two groups touch the same file, keep their hunks apart and say which hunks belong to which group.

| Group | Findings | Main files (from the audit) |
|---|---|---|
| G1 | C1 fan icon backdrop | `ui/ui_fan.c` (shared UI: LVGL and the C library only) |
| G2 | C4 silent-play spin, C11 LED sampling in fixed modes | `platform/cc35xx/asset_player.c`, `av_player.c`, `led_strip.c`/`led_fx.c` as needed |
| G3 | C5 stereo PCM16 span copy | `assets/asset_audio.c` |
| G4 | C10 audio worker parks when stopped | `platform/cc35xx/audio_i2s.c` |
| G5 | C3 S2V header state reuse, C7 one CMAC update per full record, C8 no in-place CTR bounce | `firmware/siv_demo/core/*`, `firmware/siv_demo/siv_hsm.c` |
| G6 | C2 single CRC pass with CRC combine | `assets/asset_pack.c`, `assets/asset_http.c` |
| G7 | C9 console poll back-off | `firmware/cc35xx/app/main_app.c` (and the poll helper it uses) |

## Requirements per group

- **G1:** the fan scene must look the same. Prove it in the simulator. Before changing code, run the normal sim build and save BMP screenshots of the fan scene at several icon phases and at least two duty values (arc segment under the icon differs), plus one with the arc focused/selected if that changes its colour. Save them under `build/cpu2/before/`. After the change, save the same set under `build/cpu2/after/` and compare pixel by pixel. Identical is the target. Any difference must be listed with its pixel count and reason. Rebuild the backdrop on duty, style, scene or colour-format changes only. Rule 9: never copy the sim executable. Run only what the build produces in place.
- **G2:** silent playback sleeps to near the deadline instead of spinning (one-tick jitter is fine; no drift over a long play; stop/upload stays responsive; catch-up frames unchanged). LED edge sampling and publishing are skipped when the LED mode can't show ambient colours. AUTO, including during OTA overlays, behaves as now.
- **G3:** PCM16 stereo from an aligned source is copied in spans. Mono, IMA, short final block, loop boundaries, seek and the stop fade stay on the existing path. Host test: byte-identical output against the current per-sample path across block and loop boundaries.
- **G4:** the worker blocks on a notification only when fully stopped. Start, stop, pause, resume and error paths still wake it, with no lost wake. The progress watchdog and the 50 ms drain bound stay as they are.
- **G5:** cryptographic output must be identical. Keep the full tag comparison, authentication before any FWU use, wiping of plaintext on every exit, and the SDK cleanup. Tests: the RFC 5297 vectors that exist, every existing SIV2 container test, early and late tampered records, a short final record, an aborted transfer followed by a clean one, and the cached header state cleared on completion, abort and error.
- **G6:** the board computes each payload byte's CRC once. The whole-pack CRC is formed by combining the header/table CRC with the entry CRCs. Never trust CRCs from the sender. Malformed layouts fall back to the full recompute, so rejection behaviour doesn't change. Tests: good pack, damaged payload, damaged table, damaged whole CRC, odd chunk splits, including splits inside header fields.
- **G7:** back off after repeated empty reads, to about 10 ticks total, and drain at once on activity. Serial bulk loading (`tools/packload.py` path) must not lose bytes: show the worst-case gap against the 8,192 B RX ring at 4 Mbaud.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes, with new or updated host tests for G1 (sim BMP comparison documented), G3, G5 and G6.
- [ ] `scripts/build-fw.ps1` builds with 0 warnings in our files. If the 16 MB demo variant can't build in the worktree (`build/assets-short.bin` unreadable), say so. The reviewer builds and signs on master.
- [ ] `scripts/memmap.ps1` before/after table for DTCM, DMEM and flash per group, if you could build firmware.
- [ ] `docs/cpu-audit.md`: add a short "CPU2 implementation" section, one paragraph per group (what changed, how it was tested). Don't change the existing findings text.
- [ ] `docs/software-limitations.md` updated if any group changes how SDK code is used (G4, G5 likely).

## Final message format

1. Files changed, **grouped by G1–G7**, with the hunks of shared files assigned to groups.
2. Per group: design in two or three lines, tests added, and any deviation from the audit's proposal.
3. Check and build results; memmap table if available.
4. Exact board steps for each group: what to compare against the CPU1 baseline run (A–I in the handoff) and what result means "merge".
5. Risks and anything you could not verify without the board.
