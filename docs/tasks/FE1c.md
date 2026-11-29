# Task FE1c: the priority-0 RTC interrupt that blocks mode 2

**Starting point:** latest commit (FE1b merged). Read first: `AGENTS.md`, `docs/tasks/FE1.md`, `docs/tasks/FE1b.md`, `docs/erase-audio.md`, `platform/cc35xx/audio_erase.{c,h}`, plus the SDK sources (read-only) that enable and handle `INT_RTC_EVENT_IRQ` (IRQn 49, exception 65): look in `source/ti/drivers/power/`, `kernel/freertos/dpl/` (ClockP/TimerP), and `source/ti/devices/cc35xx/driverlib/`.

## Board result, 2026-11-29 03:30 (FE1b mode 2, 4 MB, Wi-Fi off)

```
erase_irq_windows=0 erase_irq_skipped=44 erase_skip_mask=0x200 erase_skip_irq=49
audio_underruns=44 audio_silent_ms=4774 (tone kept retrying; stress 128 erases, p50 26.0 ms, max 31.1 ms)
```

The only failed check: IRQ 49 = `INT_RTC_EVENT_IRQ` is enabled at **priority 0**. The stock SDK erase masks only priorities 1-15 (BASEPRI 0x10), so this RTC interrupt is already live during every stock sector erase.

## Questions (answer with file and line references)

1. Who enables the RTC interrupt at priority 0, and why: Power or ClockP, or sleep and wake-up?
2. Where its handler and everything it calls live (CRAM or XIP flash). Use our link map.
3. Since it already fires during stock erases: if its handler is in flash, what happens to an XIP fetch during a sector erase on this chip? Look at the TRM text (`C:/Users/ido42/Documents/Repos/doom_cc35/build/trm.txt`, the OSPI/XIP chapters on direct access while a STIG command is active) and at any SDK comment. This decides whether "the CPU must not fetch from flash during erase" is a hard fault or just a stall.

## Deliverables

- Change the isolation rule so mode 2 can run safely. Choose from the evidence:
  - (a) Allow a priority-0 IRQ whose vector and handler path are proven to be in RAM. The audit checks this at build time, the runtime check compares the vector entry.
  - (b) Lower the RTC IRQ to a maskable priority for the length of each erase window and restore it afterwards, exactly as the I2S priority is raised and restored. Then document the delay this adds to RTC events (at most one sector erase, about 32 ms measured).
  - (c) Another option you can justify.
- Keep every other safety property. Log the change in `docs/software-limitations.md`.
- Record the answer to question 3 in `docs/chip-limits.md` if it's a chip property.

## Boundaries

As FE1b: no git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Run one build at a time. The production image stays byte-identical. Don't edit `docs/ROADMAP.md` or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes
- [ ] Stress builds with `CC35_ERASE_AUDIO=0` and `=2` (4 MB, `CC35_XFLASH=0`) link with 0 project warnings; the RAM audit passes
- [ ] The production image is byte-identical

## Final message format

Answers 1-3 with references; the chosen rule and why; files changed; commands with results; the board A/B/A (0, 2, 0) expectation; risks.
