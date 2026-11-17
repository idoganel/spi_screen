# Task F1b: `LCD VERIFY`, a screen-less SPI loopback check of every DMA path

**Status: dropped (2026-11-17).** The owner had already verified 8-bit DMA from DTCM is intact. Kept as a record; SPI1 `CTL1.LBM` loopback remains an option if a screen-less data check is ever needed.

**Starting point:** latest commit (F1 merged). You run in a git worktree, **in parallel with task F2** (LVGL port), which edits `platform/cc35xx/lcd_test.*`, `lcd_console.c`, `config/`, `ui/`, `sim/`, the makefile and docs. Keep your edits to existing files minimal and additive (new functions at the end of a file, one dispatch branch + one help line in `lcd_console.c`, one makefile source entry) so the reviewer can merge both. Don't edit `docs/ROADMAP.md`. Read `AGENTS.md`, `docs/PLAN.md`, `docs/firmware.md`, `platform/cc35xx/st7789.{c,h}`, `st7789_math.*`, `lcd_test.c`, `lcd_console.c`. TRM text: `C:/Users/ido42/Documents/Repos/doom_cc35/build/trm.txt` (SPI chapter 18, `CTL1.LBM` near line 59912; host DMA chapter 11). doom_cc35's `st7789_dma_probe` (read-only) is a model for the negative control. **No git writes, no hardware, no network, never open `secrets/`.**

## Goal

The panel is not connected to the board right now, so nothing can be checked by eye. SPI1's `CTL1.LBM` loops the TX shifter into the RX shifter, and the driver already DMAs RX into a DMEM buffer (`st7789_rx`). `LCD VERIFY` uses that to prove, byte for byte, that each DMA source path puts the right bytes on the wire, including **8-bit DMA straight from DTCM**. A negative control (16-bit DMA straight from DTCM, the known chip-limit #3 bug) shows the check can detect a broken path.

## Deliverables

### 1. Driver hooks (`st7789.c/.h`, additive)
- `int st7789_loopback(int enable)`: set/clear `CTL1.LBM` on the open SPI1 instance following TRM rules (EN=0 while changing configuration, like F1/doom `st7789_apply_tuning`), and make sure the SDK re-open/wake paths don't silently lose or keep it (document which). Loopback must be off after `LCD VERIFY`, on success or failure.
- Read access to the received bytes of the last transfer (e.g. `const uint8_t *st7789_last_rx(size_t *bytes, unsigned *frame_bits)`), with the layout the SDK uses for 8- and 16-bit frames (16-bit frames land as native `uint16_t`).
- A diagnostic raw send that bypasses the source policy, used only by the negative control: 16-bit frames DMA'd directly from a DTCM buffer. Mark it clearly as a diagnostic and keep it unreachable from normal paths.
- If one transfer is longer than the RX buffer, either verify per chunk inside `st7789_wait` (preferred: a verify hook called per completed chunk) or limit VERIFY to ≤ 16,320-byte bands. Say which.
- DC/CS behaviour: with no panel attached it doesn't matter, but don't leave the panel in a bad state if one is attached (send no window/RAMWR commands during verify, or restore them after).

### 2. `platform/cc35xx/lcd_verify.{c,h}` + console `LCD VERIFY`
For each case, fill a source band with a pattern that catches byte swaps, dropped/duplicated/zeroed words and offset errors (e.g. pixel i = a 16-bit value that differs in both bytes and isn't symmetric, plus a counter), send it, and compare the RX bytes with the expected **wire-order** byte stream (high byte first per pixel):

| Case | Source | Frames | Expected |
|---|---|---|---|
| `dmem16` | DMEM, native RGB565 | 16-bit | PASS |
| `dmem8w` | DMEM, wire order | 8-bit | PASS |
| `dtcm8` | DTCM, wire order, **direct DMA** (assert the plan was direct, not staged) | 8-bit | PASS (the thing we want to prove) |
| `dtcm8c` | DTCM, native, `st7789_swap_inplace` in place, then direct 8-bit | 8-bit | PASS |
| `dtcmnat` | DTCM, native, normal API (policy stages via DMEM) | 8-bit | PASS |
| `neg16` | DTCM, native, raw 16-bit direct DMA (diagnostic) | 16-bit | expected FAIL with every other word zero; report it as "control: bug reproduced" or "control: NOT reproduced" |

Test at least two sizes per case: a full 16,320-byte band and an odd length / odd alignment where the API allows it. Repeat each case N times (`LCD VERIFY [n]`, default 20) at 40 MHz, also once at a low clock (e.g. 1 MHz) to rule out timing effects.

Output, one line per case: `VERIFY dtcm8 PASS bytes=16320 reps=20` or `VERIFY dtcm8 FAIL first=@123 exp=f8 got=00 mismatches=8160`, then a summary line `VERIFY RESULT PASS|FAIL`. Negative control lines are reported separately and don't make the result FAIL.

### 3. Tests and docs
- Host tests in `tests/fw/` for the pattern generator and the comparator (expected-stream builder for native vs wire order, mismatch reporting, "every other word zero" detection).
- `docs/firmware.md`: a short `LCD VERIFY` section (what loopback proves and what it doesn't: it proves the bytes leaving the SPI shifter, not the panel's interpretation).
- `docs/chip-limits.md`: leave the existing DTCM entry; add nothing until the board run.

## Acceptance criteria

- [ ] `scripts/build-fw.ps1 -Clean` builds, 0 warnings in our files.
- [ ] `scripts/check.ps1` passes.
- [ ] Changes to existing files are small and additive, as described above.
- [ ] Nothing written outside the worktree.

## Final message format

1. Files changed (and the exact lines added to shared files).
2. Design: how LBM is set and restored, RX layout, how the direct-vs-staged path is asserted, the negative control.
3. Numbers: image size delta.
4. How it's tested.
5. Exact console commands for Claude and the expected output.
6. Risks (e.g. whether RX DMA keeps up at 40 MHz in loopback, SDK wake re-init).
