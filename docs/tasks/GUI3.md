# Task GUI3: play the demo clip straight from main flash

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/demo-gui.md`, `tools/demo_gui/` (all of it), `tests/test_demo_gui.py`, `tests/test_demo_gui_offscreen.py`, `scripts/build-16mb-demo.ps1`, `tools/embed_assets.py`, and in `platform/cc35xx/asset_player.c` the `ASSET SRC` and `ASSET LIST` handlers. `docs/assets.md` describes the three pack sources.

## Background

The firmware already has three pack sources:
- `ASSET SRC psram`: a pack uploaded over Wi-Fi (`POST /pack`). It's lost on power-off. This is what the panel uses today.
- `ASSET SRC flash`: the built-in pack, linked into the firmware image (`.asset_flash`, `tools/embed_assets.py`). The CPU reads it in place from XIP main flash; the boot line and `ASSET LIST` say `src=builtin`. On the 4 MB part it only held small test clips.
- `xflash`: the external SPI flash, not fitted any more.

On the 16 MB W25Q12PW each firmware slot holds 6,750,228 signed bytes, and the firmware is about 1.78 MB. So a real clip fits in the built-in pack.
- The owner's clip, the first 4 s of `new_vid.mp4` (owner media, never commit it), packs to 3,038,511 B: `v_new`, 240x240, 120 frames at 30 fps, plus `v_new_audio` at 44.1 kHz stereo.
- The reviewer built it as 16 MB versions 0.5.0.0 and 0.6.0.0:
  ```
  python -B tools/assetpack.py build build/vf1/newvid-4s.bin --video v_new new_vid.mp4 --seconds 4 --fps 30 --size 240
  scripts/build-16mb-demo.ps1 -Versions 0.5.0.0,0.6.0.0 -MakeVariables CC35_DEMO=1,ASSET_PACK=build/vf1/newvid-4s.bin
  ```
  The second line runs through a `-Command`-style wrapper, because `-File` cannot pass arrays.

**The target is the owner's first highlight, video + audio + update, played from flash with the clip's own audio track.**
- Audio from the built-in pack is supported by design: the CPU decodes into a DMEM ring, and no audio DMA reads flash (`docs/audio.md` lines 93 and 392).
- It has never been tested on the board, because the old built-in pack had no audio (`docs/audio.md` line 557).
- Check in the code that `ASSET PLAY` with audio really takes the audio entry from the selected built-in pack. Report anything that would stop it, but don't change the firmware.

## Deliverables

1. **Panel source choice:**
   - A visible, presentation-grade control next to the highlight buttons: "Clip from: RAM | Flash" (or similar wording that fits the panel). The highlights and the plain Play both use it.
   - Settings: `source` (`psram` or `flash`, default `psram`) and `flash_clip` (default `v_new`), validated like `clip`.
2. **Flash path:**
   - Send `ASSET SRC flash`, then `ASSET LIST`, and use `flash_clip`. Never upload a pack.
   - If the running image has no such built-in clip (or no audio track for the A/V highlight), reject with a clear message. For example: "This firmware has no flash clip. Install 0.5.0.0 or later."
   - The result summary and status say the clip played from flash.
3. **PSRAM path:**
   - Unchanged, except that it must recover from a board left on `src=builtin`.
   - Try `ASSET SRC psram` first. Upload only if that fails, or if the clip is still missing afterwards. Today a valid PSRAM pack would be uploaded again only because the source was switched away.
4. **Build script:** add `-AssetPack <path>` to `scripts/build-16mb-demo.ps1`, passed through as `ASSET_PACK`. Also add a switch, or a rule, that writes an update file for the first version too. The reviewer needed `update-0.5.0.0.siv` by hand for a board that runs 0.4.0.0.
5. **Tests:**
   - Unit tests for the source switching, the missing-clip rejection and the settings validation.
   - Extend the replay or offscreen test so the flash path runs without hardware.
6. **Docs:**
   - `docs/demo-gui.md`: the source control and its board commands.
   - `docs/assets.md`: a short "16 MB built-in clip" section with the two build commands above, the size limit (the embed limit in `tools/embed_assets.py`, and the signed slot budget from `tools/mb16_layout.py`), and the trade-off: a bigger update file and longer install transfer.

## Boundaries

No git writes, hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Don't commit or copy `new_vid.mp4` or any pack built from it. No firmware changes: the firmware already supports `ASSET SRC flash`. If you find it can't play this clip from flash, stop and report. Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes (the PySide6 tests may skip in your sandbox; say so)
- [ ] `python -B tools/demo_gui.py --help`, or the offscreen test, still starts
- [ ] Default settings behave exactly as before (`source=psram`)

## Final message format

Files changed; how the control looks (a short description); the board commands each path sends; tests run, with results; the exact board steps for the reviewer:
1. install 0.5.0.0;
2. Flash highlight;
3. RAM highlight;
4. switch back.

Then risks.
