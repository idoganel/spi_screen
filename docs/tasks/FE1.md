# Task FE1 (experiment): keep audio playing through flash erases

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/flash-radio.md` (FR1, `FLASH STRESS`, `CC35_FLASH_RADIO_TEST`), `docs/audio.md`, `platform/cc35xx/audio_i2s.{c,h}`, `common/ota/siv_ota.c` and `firmware/siv_demo/app/siv_fwu.c` (how the install pauses audio for the erase, O1b2), `firmware/cc35xx/cc35xx_freertos.cmd` (CRAM `.TI.ramfunc`, DTCM and DMEM placement), `tools/fw_audit.py` (the CRAM flash-routine audit), `docs/chip-limits.md`, `docs/software-limitations.md`, and in the SDK (read-only): `source/ti/drivers/xmem/XMEMWFF3.c` (around lines 1300-1340: `HwiP_disable()` around each `FlashSectorErase`), `source/ti/drivers/xmem/flash/FlashWFF3.c`, the CC35xx `HwiP` implementation (find where `HwiP_disable` is defined for FreeRTOS, under `source/ti/drivers/dpl/` or `kernel/freertos/dpl/`), the I2S driver used by `audio_i2s.c`, and the FreeRTOS config (`configMAX_SYSCALL_INTERRUPT_PRIORITY`). doom_cc35 `docs/chip-limits.md` #7 is read-only context.

## Why (owner, 2026-11-29)

Every 4 KiB sector erase runs with interrupts masked: the CPU must not fetch from flash while the flash is erasing. A whole OTA slot is about 1,650 sectors at 25-30 ms each, so the install pauses audio for the whole erase (O1b2) and the demo goes silent for 40-75 s. The owner's idea: keep the I2S interrupt and everything it touches in internal RAM (CRAM/ITCM for code, DTCM/DMEM for data), and leave that one interrupt enabled during the erase so audio keeps playing.

## What to find out first (report with file and line references)

1. What `HwiP_disable()` does on this port: PRIMASK (everything) or BASEPRI (up to a priority level). If BASEPRI, which priorities stay live, and whether an interrupt above `configMAX_SYSCALL_INTERRUPT_PRIORITY` can be used (it must not call any FreeRTOS API).
2. Where the vector table lives (VTOR): flash or RAM. Also which code runs on an I2S interrupt: the SDK I2S driver ISR, the DMA handling, our callback in `audio_i2s.c`, and everything they call or read. Is any of it in flash today?
3. How the I2S DMA chains blocks: how many blocks it can play with no CPU (current plus preloaded next), and what the ISR must do per block.
4. Whether the I2S DMA source must stay in DMEM. AGENTS rule 7: 16-bit DMA from DTCM is broken for SPI; check whether that applies to I2S or don't use DTCM for its source.

## Variants (build variable `CC35_ERASE_AUDIO=0|1|2`, default 0)

- **0, today:** audio paused during erase (unchanged).
- **1, bigger blocks, no interrupt change:**
  - Don't pause audio during erase.
  - Make the I2S block length a build variable (`CC35_AUDIO_FRAMES`, keep the ring count) large enough that the preloaded DMA covers a typical sector erase. Interrupts come back on between sectors, so the audio task (the highest priority) can refill then.
  - Make sure the eraser yields: the restore at each sector end must let the woken audio task run.
- **2, owner's idea, I2S interrupt live during erase:**
  - Do whichever of these fits the findings: give the I2S interrupt a priority above the mask level (if `HwiP_disable` uses BASEPRI), or replace the masking around the sector erase with our own wrapper that masks every interrupt except I2S. Don't edit the SDK; log any wrapper in `docs/software-limitations.md`.
  - Put the I2S ISR path, the vector table if needed, and all data it touches in RAM. Add an audit (map check in `fw_audit.py`) that fails the build if any function reachable from that ISR is outside CRAM/ITCM, or any data it reads is outside DTCM/DMEM.
  - During erase the ISR may only re-arm DMA blocks that are already decoded in RAM, and set flags; no FreeRTOS calls. Size a RAM reserve (`CC35_ERASE_AUDIO_MS`) so the ISR can serve the measured maximum sector erase; report the DMEM cost.
  - If the interrupt can't run safely (for example an XIP fetch would happen anyway), say so with evidence and stop variant 2.

## Measurement (for the reviewer's board run)

- Extend `FLASH STRESS` (or add a small console command in the same opt-in build) so it runs sector erases while audio plays (`AUDIO TONE 1000 <ms>`, or the pack's audio) and reports:
  - the sector-erase time histogram (p50, p99, max);
  - audio underruns, `min_ring`, and I2S errors;
  - for variant 2, the longest I2S ISR service gap seen during an erase.
- Keep the stress region inside the asset store, and make it follow `asset_flash_store_layout` so it also works with `CC35_FLASH_MB=16`, where the store moved to `0x1b3000`.
- Give exact board commands for an A/B/A (0, 1, 2) on the current 4 MB IS25WJ032F board, and the same for the 16 MB W25Q12PW.

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Run one build at a time. Don't change the shipped OTA behaviour: the install keeps pausing audio unless `CC35_ERASE_AUDIO` is set. The default product must stay byte-identical (`CC35_ERASE_AUDIO=0`, `CC35_FLASH_RADIO_TEST=0`). Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes, with host tests for any new logic you can split from the SDK (block sizing, the RAM-reserve ring, the ISR erase-mode state machine)
- [ ] Builds with 0 project warnings: default (byte-identical), `CC35_FLASH_RADIO_TEST=1` with each `CC35_ERASE_AUDIO` value on 4 MB, and one on `CC35_FLASH_MB=16`; the variant-2 RAM audit passes
- [ ] The findings section answers the four questions with references

## Final message format

1. Findings 1-4 with references
2. Design of variants 1 and 2 (or why 2 is impossible)
3. Numbers: flash and DMEM per build
4. Commands run with results
5. Board A/B/A procedure with expected output
6. Risks
