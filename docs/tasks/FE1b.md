# Task FE1b: why mode 2 skipped every erase window, and comparable audio stats

**Starting point:** latest commit (FE1 merged). Read first: `AGENTS.md`, `docs/tasks/FE1.md`, `docs/erase-audio.md`, `platform/cc35xx/audio_erase.{c,h}`, `common/audio_erase_core.h`, `platform/cc35xx/audio_i2s.c`, `platform/cc35xx/flash_stress.c`, `common/flash_stress_core.c`, and the SDK files FE1 cited: `HwiPWFF3_freertos.c`, `interrupt.c` (VTOR relocation), and `I2SWFF3.c`.

## Board result, 2026-11-29 (board #2X, 4 MB IS25WJ032F, Wi-Fi off)

A/B/A with modes 0, 1, 2, 0: `AUDIO TONE 1000 60000` (22.05 kHz), then `FLASH STRESS 4 32 0 4096`. Logs are in `build/bench/fe1/`.

| Mode | erase p50 / p99 / max (µs) | audio |
|---|---|---|
| 0 | 25,999 / 30,999 / 32,012 | underruns=4, recoveries=3, then `running=0` at about 4.3 s (position 96,000) |
| 1 | 25,999 / 30,188 / 30,188 | the same |
| 2 | 25,999 / 29,999 / 30,408 | the same, plus `errors=4`; **`erase_irq_windows=0 erase_irq_services=0 erase_irq_skipped=4`** |
| 0 | 25,999 / 31,300 / 31,300 | the same |

So mode 2's `audio_erase_irq_isolated()` refused every window, and the audio gave up after its recovery limit in every mode. Mode 2's `AUDIO STATUS` after the run: `failed_recoveries=3 failed=1`.

## Deliverables

1. **Skip reasons:**
   - Record why `audio_erase_sector` skips: a bitmask or one counter per condition (PRIMASK set, BASEPRI ≠ 0x10 with the actual value, priority grouping, VTOR ≥ 0x8000 with the actual VTOR, I2S vector not ours with the actual entry, I2S disabled or at priority 0, PendSV or SysTick at 0, another enabled IRQ at priority 0 with its number).
   - Print them in `FLASH STRESS STATUS` and `AUDIO STATUS`.
   - Find the likely cause from the code and the SDK first, and fix it if it's a wrong assumption in the check. For example: VTOR in CRAM may sit at an address ≥ 0x8000; check the CRAM base in the linker file and TRM. Or `HwiP_disable` may set a different BASEPRI on this path; check `XMEMWFF3_erase`. Or the vector entry may be the SDK dispatcher rather than our ISR, if registration happens differently.
   - Keep every safety property: never run with a flash-resident handler at priority 0.
2. **Comparable audio stats under stress:**
   - In the opt-in stress build only, the tone must keep playing through underruns (no give-up after 3 recoveries), so every mode runs the full stress.
   - Report the total underruns, the total silent time (ms) if it can be measured, and the number of erase windows with no gap.
   - Production audio behaviour is unchanged.
3. Update `docs/erase-audio.md` with the board table above and the cause.

## Boundaries

As FE1: no git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Run one build at a time. The production image must stay byte-identical. Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes
- [ ] Stress builds with `CC35_ERASE_AUDIO=0` and `=2` (4 MB, `CC35_XFLASH=0`) link with 0 project warnings, and the mode-2 RAM audit passes
- [ ] The default production image is byte-identical (ELF load segments)

## Final message format

The cause, with references; files changed; how skip reasons print; commands with results; the board steps for an A/B/A (0, 2, 0); risks.
