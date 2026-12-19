# To do

Open checks that need a board. Task specs and finished work are in [ROADMAP.md](ROADMAP.md).

## 1. Keep the audio running through the erase (FE1c)

**Question.** Can a clip with audio keep playing while the update slot is erased, so that the picture no longer stands still?

**State.** `CC35_ERASE_AUDIO=2` runs the audio interrupt from internal RAM and keeps 60 ms of sound ready. The earlier version, FE1b, still broke up on the board, because an enabled clock (RTC) interrupt made the code skip its protection every time. FE1c fixes that and was merged on 2026-11-29 (`66bf57d`), but it has never run on the board. Background: [erase-audio.md](erase-audio.md).

**Steps**, on the 16 MB board with the W25Q12PW:

- [ ] Save what is on the board first. The test overwrites the asset store and replaces the firmware.
- [ ] Build and flash the stress image with `$mode` set to 0, then 2, then 0 again. Use a version that doesn't overwrite a demo image in `build/mb16/`:

  ```powershell
  powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables "CC35_FLASH_RADIO_TEST=1 CC35_ERASE_AUDIO=$mode CC35_XFLASH=0 CC35_FLASH_MB=16 VERSION=0.2.0.0"
  powershell -ExecutionPolicy Bypass -File scripts/flash-16mb.ps1 -Version 0.2.0.0
  ```

- [ ] For each mode, run the console commands in [erase-audio.md, "Reviewer board run"](erase-audio.md#reviewer-board-run) and listen to the tone.
- [ ] If mode 2 passes, build the demo image with it and install an update into a slot that needs erasing, during a clip with audio. This shows whether the picture keeps moving too.
- [ ] Put the demo image and the clip back.

**Pass.** In mode 2 the tone has no gaps, `audio_underruns=0`, `audio_silent_ms=0`, `erase_irq_windows=128` and `erase_irq_skipped=0`.

**Risk.** The average erase is about 10 ms per sector, but this flash chip's listed maximum is 400 ms. One slow sector would outlast the 60 ms reserve.

## 2. Measure a flash erase during a clip without audio

**Question.** How much does a silent clip slow down while the slot is erased?

**State.** The owner saw the clip keep playing, slower, on the board (reported 2026-12-16). There are no numbers. With audio, the picture stands still for the whole erase, about 17 s.

**Steps**, with the demo image:

- [ ] Make sure the inactive slot needs erasing: no **Pre-erase** beforehand, and no trial or staged image. For example, reject a trial image and reboot.
- [ ] Turn on the frame trace, start the clip with `ASSET PLAY v_real 24 noaudio`, and install an update after 5 s of video. `build/bench/install-av-2026-12-04/install_av.py` does this for a clip with audio. It is git-ignored, so it may exist only on one PC.
- [ ] Repeat three times, once of them with the **Flash** clip.
- [ ] Do the same for **Pre-erase** with the LVGL fan screen showing, and note its frame rate.

**Record.** Frame rate during the erase, longest and p99 frame gap, late frames, erase time, and how much later than normal the clip ends. Take the times from the frame trace or another real-time clock source. The 1 ms system tick loses time during an erase.

**Afterwards.** Put the result in [demo-qa.md](demo-qa.md), sections 4 and 5.

## 3. LEDs freeze for 2.6 s at the end of a Wi-Fi pack upload

**Found.** 2026-12-19, LED5 ring test, image `0.6.0.6`. `LED AUTO`, then a 6.3 MB `tools/packpush.py` upload without play: worst LED gap 2,622 ms. The play that followed had a 67 ms worst gap.

**Implemented in [UPL1](tasks/UPL1.md).** The console (priority 8) used to scan about 12.6 MB for a 6.3 MB upload. The HTTP worker (priority 1) now checks the whole pack and each entry as it writes each chunk, using a 1,024-byte CRC table in flash. The console compares the results, validates the manifest and blocks, then commits the retained pack. Other callers still recompute the CRCs.

The upload reply and `/status` → `last_upload` report elapsed time on the LED task's microsecond RTC. `crc_ms` sums the CRC intervals after each copy. `finish_ms` runs from the console taking the finish request through display return and snapshot refresh. Both include any preemption.

**Host measurement.** Win32 Release `test_assets`, ten passes over the same 6,300,000 bytes, median of three runs. The old CRC reached 164.9 MB/s and the byte table reached 310.3 MB/s. Counting both CRCs gives about 6.4 ms/MB on the host.

**Board estimates, pending measurement.** If CRC work accounted for most of the old gap and the M33 sees a similar speedup, allow about 220 ms/MB during reception (2,622 ms ÷ 6.3 MB ÷ 1.88). The 300-frame ring clip has 2,400 descriptors (28,800 bytes, a few ms) and no audio. For clips with audio, validation checks one descriptor per frame (at most 150 per track) and a few ADPCM bytes per block. Allow a few ms for retention, which writes a 64-byte header between two cache flushes. None of these steps scans the full payload. With up to one 15 ms sleep for the paused LVGL task, expect roughly 5–30 ms for the finish on the fan screen.

- [ ] Compare signed 16 MB demos `0.6.0.6` and `0.6.0.7` on board #2X with Wi-Fi already joined. For each run issue `LED AUTO` to reset the gap, then `LED STATUS`, run `python -B tools/packpush.py <IP> build/ring-test.bin` without play, wait for another LED frame and issue `LED STATUS` again. Record `max_gap_us`, errors, upload seconds (`bytes / (1000 × host_kb_s)`) and the new `finish_ms` and `crc_ms`. Look for `finish_ms < 50`, no multi-second LED gap and zero new LED errors.

## 4. Half-second stall when Wi-Fi joins again

**Found.** 2026-12-19, image `0.6.0.6`. `tools/wifi.py join` while the board was already joined: worst LED gap 34 ms before, 577 ms after. The first join after a boot showed a 542 ms LED transfer. The screen stalls too.

- [ ] Find which step holds the CPU or masks interrupts (profile write to flash, disconnect/reconnect).
- [ ] Decide whether it matters: it happens only on a join, not during a demo.
