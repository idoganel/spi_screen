# Dyson CC3551 Benchmark - Test Specification

Status: DRAFT v2, scope changed (no external flash; internal flash + PSRAM only)
Source: email thread "[DYSON] CC3551 opportunity" (Kien Nguyen, 6-10 Nov 2026), plus internal scope update

## 1. Objective

Show whether the CC3551 (Cortex-M33 at 160 MHz) has enough system-level performance and CPU headroom to replace the ESP32-C5 (RISC-V at 240 MHz) in Dyson's LCD + OTA + audio use case.

Hardware fit was already confirmed by Dyson SEA. This benchmark covers software performance only.

The demo is a fan product: a fan screen on the LCD, a real PWM fan, a video on button press, audio, and OTA that mostly replaces video assets.

## 2. Platform and demo definition

| Item | Value |
|---|---|
| MCU | CC3551, Cortex-M33 at 160 MHz |
| Internal flash | 4 MB (holds firmware, compressed assets, OTA data) |
| PSRAM | 8 MB (decompression target, LVGL buffers, working RAM) |
| External flash | Not used |
| Display | ST7789, 240 x 240, SPI, RGB565, 30 fps |
| UI | LVGL, fan screen |
| Fan | Small 4-wire server fan (Delta), PWM drive, tach input |
| Audio | Simple melody through I2S, settable via UART or Wi-Fi |

### 2.1 User flow

The LaunchPad has two buttons. BTN1 is NAV, BTN2 is FUNC. **The authoritative button map and state machine are in [architecture-plan.md](architecture-plan.md) sections 2 and 2.1; the NAV/FUNC rows below are superseded by it** (two screens only: watch and fan, with video as a full-screen mode).

| Input | Action |
|---|---|
| Idle (watch screen) | Low-power analog watch face. Simple LVGL scene: hands update once per second, or per minute if the screen can sleep. Backlight dimmed. The fan is off or at its last set speed. |
| Any button click on watch | Wake: transition to the active fan control screen (as in the spi_screen demo). Backlight to full. |
| Active (fan screen) | Speed, mode, RPM. Real fan runs at the set PWM duty. |
| Inactivity timeout (suggest 15 s, no video playing) | Return to the watch screen and drop to low power. |
| NAV short | Next screen in the active set: Fan -> Video -> Audio -> Status (OTA progress, CPU, fps), then back to Fan. |
| NAV long | Back to the watch screen from anywhere. Stops a playing video. |
| FUNC short | Acts on the current screen. Fan: step speed (off / low / med / high). Video: play the selected clip, press again to stop. Audio: start or stop the melody. Status: reset the counters. |
| FUNC long | Audio mode toggles on and off from any screen. The melody keeps playing during video. |
| Background | OTA download, decrypt, flash erase and write. It mostly replaces the video assets. Owned by the OTA/HSM work (see 2.3). |

For the benchmark, a script drives both buttons (GPIO injection or a UART command that fires the same handler) so the runs are repeatable. The physical buttons must still work for the demo.

### 2.3 Split of work

| Area | Owner | Notes |
|---|---|---|
| OTA transport, flash write, HSM / AES-128-SIV decrypt | Separate agent (OTA/HSM work) | This spec only needs its results: OTA time, CPU cost, longest flash stall, whether it runs from RAM |
| UI, buttons, video (LZ4), fan PWM + tach, audio, metrics | This work | |

The two parts meet at T1 and T2, where OTA runs under the live UI. Agree on one interface: a start trigger, a progress counter, and a done flag with timestamps.

### 2.2 Workload blocks

| Block | Requirement | Source |
|---|---|---|
| Display | ST7789, 240 x 240, SPI, 30 fps | Kien 10 Nov, user |
| UI framework | LVGL | Kien 6 Nov |
| Video | 240 x 240, 30 fps ideal, LZ4-compressed on internal flash, decompressed into PSRAM | Kien 10 Nov, user |
| Fan control | PWM drive, tach read with gptimer, RPM computed | User |
| Audio | Melody on I2S, settable via UART or Wi-Fi, works during video | User |
| OTA | AES-128-SIV decryption, internal flash erase and write, runs while the UI and video are active | Kien 6 Nov, user |
| OTA content | Mostly video assets | User |

## 3. Video playback modes (two baselines)

Raw video is 115,200 B per frame, about 3.45 MB/s at 30 fps. PSRAM is 8 MB, so a fully decompressed clip is limited to roughly 60 frames (about 2 s) once the LVGL buffers and OTA buffers are taken out. Both modes are measured, as requested.

| Mode | How it works | Expected trade-off |
|---|---|---|
| P1 Preload | On button press, decompress the whole clip into PSRAM, then play from PSRAM | Short clips only. A start delay, then a low steady CPU load. |
| P2 Stream | Decompress frame by frame into a PSRAM ring buffer during playback | Any clip length. Steady CPU load during playback, and the flash read must keep up. |

Also record the fps ceiling per mode: the highest frame rate that holds with no drops (target is 30).

## 4. Test scenarios

| ID | Name | Active workloads |
|---|---|---|
| B1 | Fan screen only | LVGL fan screen plus PWM fan and tach |
| B2 | Video only | B1 plus button-triggered video (run in P1 and P2) |
| B3 | OTA only | OTA download, decrypt, flash write, no UI load |
| T1 | LCD + video + OTA | B2 plus OTA running at the same time (P1 and P2) |
| T2 | T1 + audio | T1 plus melody on I2S, long press toggles it |

Each run: OTA goes start to finish while the fan screen is live, and a video is triggered repeatedly (for example every few seconds, on a scripted button input). Repeat at least 3 times and report the worst run.

## 5. Metrics

| Metric | How to measure | Reported as |
|---|---|---|
| CPU load, average and peak | Idle-task time or DWT cycle counters | % |
| LCD frame rate | Completed SPI frame transfers per second | fps, min / avg |
| UI lag and dropped frames | Frames whose period exceeds 33.3 ms | Count and % |
| Decompress time per frame | DWT around the LZ4 call | us, avg / max |
| Button-to-first-frame latency | FUNC GPIO edge to first video frame on SPI | ms (P1 will show the preload delay) |
| Button-to-screen latency | NAV GPIO edge to the new screen on SPI, measured with and without OTA | ms |
| Missed or false button events | Scripted presses vs handled events, plus debounce check | Count |
| PSRAM bandwidth and contention | Bytes moved per second (decompress, LVGL, SPI DMA), plus stalls | MB/s |
| Longest flash stall during OTA | Max time the CPU or the video reader is blocked by erase or write | ms |
| Audio glitches | I2S DMA underruns, plus a scope or logic analyzer capture of the melody | Count |
| Fan PWM and RPM stability | gptimer tach capture, RPM sampled during OTA and video | RPM min / avg / max, deviation from setpoint |
| OTA interruptions | Failed or retried transfers, stalls longer than a set threshold | Count |
| OTA time | Timestamps at start, end of download, end of verify and write | Seconds, MB/s |
| Peak RAM | Heap high-water mark, PSRAM usage, linker map | KB |

## 6. Proposed pass criteria

Dyson has not given any. We propose these and ask them to confirm:

- LCD holds 30 fps with zero dropped frames during video and during OTA.
- Zero audio underruns in T2.
- Fan RPM stays within a set tolerance of the setpoint (suggest 2%) for the full OTA. No PWM glitch.
- OTA completes, the image verifies, and no transfer is interrupted.
- Peak CPU load stays below 80% (headroom for their application code).

## 7. Test configuration (assumptions to state in the report)

| Item | Assumption | Status |
|---|---|---|
| CPU clock | 160 MHz | Fixed |
| Flash / PSRAM | 4 MB internal flash, 8 MB PSRAM | Confirmed |
| Color depth | RGB565 | Assumed |
| Frame size | 240 x 240 x 2 B = 115,200 B | Derived |
| Min SPI throughput for full-frame refresh | ~28 Mbit/s at 30 fps, before protocol overhead | Derived |
| LVGL buffering | Partial buffers vs full framebuffer in PSRAM | Open |
| Video assets | We create our own. Dyson to supply real ones if possible. Clip length, content and compression ratio to be stated. | Open |
| OTA target | Erase and overwrite the asset partition in place if needed | Agreed for now, to be settled |
| OTA size | Dyson's ~12 MB figure is approximate. We run with what fits in 4 MB flash and extrapolate OTA time linearly to ~11-12 MB. State the method in the report. | Agreed |
| Asset format | All video assets LZ4-compressed (block mode, to be confirmed against Dyson's library) | Agreed |
| Audio | Melody, settable via UART or Wi-Fi | Format to be defined |
| Fan | Delta 4-wire fan, PWM drive, tach via gptimer | Fixed |
| OTA transport | Wi-Fi from a local server | Assumed |
| Wi-Fi stack | Runs on the separate radio subsystem, per Jon Nafziger | Verify CPU cost on host |

## 8. Open questions

### 8.1 Internal ones (we decide)

1. OTA layout: in-place overwrite of the asset partition means the video cannot play while that part is being rewritten. Do we accept that for the demo, disable the button during OTA writes, or use a staging slot (needs about 2x the asset space)? Settle before T1 is built.
2. Do flash erase and write run from RAM, and does the CPU stall on instruction fetch during erase? Verify on the CC3551.
3. AES-SIV: answered by the OTA code (see architecture-plan.md section 9). The chip has no native SIV mode, but its HSM does AES-CMAC and AES-CTR, which SIV is built from. The OTA code has an HSM backend and a software backend. Untested on the board, so HSM throughput and CPU cost are still unknown, and the HSM may conflict with I2S (SDK comment, unverified). Report both backends once measured.
4. Melody format and the command interface (UART message, Wi-Fi message).
5. Clip length and content for the test video, and the LZ4 compression ratio that gives.

### 8.2 For Dyson

6. Real video assets, length, and compression ratio.
7. How AES-128-SIV is applied: one tag over the whole image, or per-chunk tags? A single tag means the whole image is written before it is authenticated.
8. Is the image also signature-checked (secure boot)?
9. Which LZ4 library and mode (block or frame)?
10. Was OTA during display required or optional? Ian Sherlock's note and Kien's email disagree.
11. Is the OTA allowed to throttle itself while a video plays?
12. Which numbers make Dyson say yes? Are they comparing against ESP32-C5 numbers? If so, the same test must be measured on their platform.
13. Does the real application add other CPU load (sensors, motor control, cloud) to include in the headroom?
14. Timeline: is there a date tied to Electronica?

## 9. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Erase or write stalls code fetch from internal flash | Frame drops, audio glitches, fan tach errors during OTA | Run flash ops from RAM, chunked writes, measure the longest stall |
| PSRAM bandwidth shared by decompress, LVGL and SPI DMA | Dropped frames | Measure contention, use partial buffers, tune DMA |
| P1 preload does not fit the clip in PSRAM | Cannot test long clips in P1 | Limit clip length in P1, use P2 for long clips |
| Software AES-SIV too slow | Long OTA time, CPU peaks | Check hardware crypto, report both |
| In-place OTA blocks video playback | Video unavailable during OTA | Decide on the OTA layout before T1 |
| Assets not representative | Results not credible to Dyson | Request real assets |
| 4 MB flash smaller than Dyson's 12 MB OTA | Looks like a CC3551 limit | State the scope change clearly in the report |

## 10. Reuse from spi_screen and constraints it already measured

The spi_screen project (same chip, LP-EM-CC35X1ET with 8 MB PSRAM, 4 MB flash) already has LVGL on the ST7789, an asset pack format with LZ4, I2S audio, Wi-Fi pack upload, flash save, and a button input module. Numbers below come from its docs (`docs/assets.md`, `docs/audio.md`, `docs/flash-radio.md`, `docs/hardware-profile.md`). They are its measurements, not ours, and need re-running in our configuration.

| Block | Status in spi_screen | What the benchmark needs |
|---|---|---|
| LVGL fan screen | Done, 50-60 fps, 72-77% CPU idle | Add NAV/FUNC screens |
| LZ4 video | Done. 30 fps full-screen from PSRAM, 0 late frames. `v_motion` (graphics-like) decodes in ~10 ms/frame, detailed content in ~26 ms/frame | Use our own clips, report both content types |
| Video decode path | Decodes in 34-row bands straight into DTCM and sends by DMA. There is no full-frame buffer in PSRAM. | This is P2 (stream) in section 3. P1 (preload) would be new code. |
| Audio | Done (I2S to a PCM5100A, PCM or IMA-ADPCM, 0 underruns during video). Audio entries limited to 5 s / 150 frames. | Melody must be generated or short. Settable via UART/Wi-Fi is new. |
| Wi-Fi upload to PSRAM | Done, 484-730 KB/s | Baseline for OTA download speed |
| Save to flash | Done, but only at boot, before the radio starts (SAVE, reset, write). Single slot, 1.31 MB usable, erase 404 ms for 62 KB | Central issue, see below |
| Buttons | LaunchPad buttons exist in `platform/cc35xx/input.c`, driven via console `INPUT CLICK` | Map to NAV/FUNC with short and long press |
| Fan PWM + tach | Not built (H2a is planned, for a 3-wire fan) | New. We need 4-wire PWM plus gptimer capture. |

### Constraints that shape the scenarios

1. **FLAG: flash writes while Wi-Fi runs (to retest, not to accept).** The rule "no flash writes while the radio runs" comes from doom_cc35 chip-limits #7. spi_screen's FR1 report says that rule was an inference from shared secure-uDMA use and was never observed as a failure. FR1 then tested it, and the rule was **not confirmed**:
   - About 4,800 erase/program/verify cycles with Wi-Fi up gave 0 data errors, 0 driver errors, 0 disconnects, on both HIF paths, under 1 MB/s UDP, HTTP polling and ping.
   - TI's own OTA example streams data into flash with `psa_fwu_write` while connected, which argues against a blanket ban.
   - The real costs are different: (a) each sector erase runs with interrupts masked for 26-31 ms on average and up to 47-60 ms; (b) with the stock SDK HIF path, flash calls can stall up to 280 ms behind Wi-Fi jobs on the shared secure uDMA. The CPU-bounce HIF (their default) removes (b).
   - The remaining failure was audio: the worst erase (47.6 ms) is longer than the ~46 ms I2S ring, so A/V + erase underruns and latches an audio failure that only a reset clears. That is a ring-size and masked-interrupt problem, not proof that the radio and flash conflict.
   - So your guess is mostly right: no evidence of a hardware conflict, and the stalls come from the SDK's masked-interrupt erase and the stock HIF path. Two questions are still open for TI: whether the radio core reads the same flash at runtime, and the worst-case sector erase time of the flash part.
   - **Our test:** run flash writes live under T1 and T2 with the CPU-bounce HIF, then try mitigations, and record each. See section 10.1.
2. **Today's OTA flow is not "write while playing".** spi_screen downloads to PSRAM, validates, then saves to flash after a reset, before the radio starts. T1 and T2 need a different flow: download, decrypt and verify in PSRAM while the UI runs, then erase and write flash in chunks while the UI runs. We measure both variants: (a) commit after a reset, with no stalls but the video is interrupted, and (b) commit live, with measured stalls.
3. **Flash budget (4 MB):** boot 0.89 MB, app slot 1.8 MB (Wi-Fi image about 1.69 MB), NVS and keys 0.17 MB, pack store 1.31 MB. Compressed video must fit that store. OTA is limited to ~1.3 MB per pack, so "interpolate to 11-12 MB" needs at least three sizes (for example 0.3, 0.7, 1.3 MB) to show linear scaling.
4. **PSRAM:** 8 MB minus the Wi-Fi heap. With the Wi-Fi image about 8.0 MB is usable. The PSRAM staging copy of the pack is the OTA buffer.
5. **Host DMA cannot read PSRAM or flash.** Pixels must pass through DTCM/DMEM bands. This confirms P2-style streaming as the natural mode, and P1 as the extra case that costs a decompress-to-PSRAM pass plus a copy.
6. **Start audio after Wi-Fi joins.** I2S started before a join wedges until reset (chip limit 7). The test sequence must be join, then audio.
7. **Dyson wants the whole OTA under the UI.** If the radio-up flash write gives stalls above 33 ms, that is a real result, not a bug. Report it with the stall histogram.

### 10.1 Experiment: live flash write during Wi-Fi

Goal: find out whether flash writes during Wi-Fi are a real limit, or only a SDK and tuning issue. Use the existing `FLASH STRESS` tool and counters from FR1 as the starting point.

| Step | Setup | Look for |
|---|---|---|
| E1 | Wi-Fi joined, CPU-bounce HIF, no UI | Repeat FR1: data errors, disconnects, erase and write time histogram. Confirms the earlier result on our build. |
| E2 | E1 plus the watch and fan screens running | Frame gaps (>33 ms) per erase, LVGL missed refreshes |
| E3 | E2 plus a video playing | Dropped frames per erase. Expect a visible stall of 1-2 frames per sector. |
| E4 | E3 plus the melody (T2) | Audio underruns per erase. Expect failure at the 47 ms worst case. |
| E5 | Mitigation A: erase one 4 KB sector at a time, yield between sectors, write 256 B pages in small chunks | Stall per erase, and total OTA time cost |
| E6 | Mitigation B: pre-erase the target region before the video or audio starts (when the device is idle on the watch screen), then program only | Programming has no masked erase, so the writes should not stall |
| E7 | Mitigation C: enlarge the I2S ring above the worst erase time, or pause audio only during an erase | Whether audio survives without a long ring |
| E8 | Stock SDK HIF path (`CC35_WIFI_BOUNCE_CPU=0`) | Quantify the 280 ms stall, so we can state what is SDK code and what is hardware |

Report for each step: erase avg/max, write avg/max, dropped frames, underruns, Wi-Fi disconnects, OTA time. If E6 or E7 gives zero drops, the answer for Dyson is "live OTA works with a pre-erase or a larger ring". If the stalls remain with the bounce path, the cause is the SDK's masked-interrupt erase, and the question goes to TI.

## 11. Deliverables

- Results table for B1, B2, B3, T1, T2 (P1 and P2 where relevant): all metrics in section 5.
- Pass or fail against the section 6 criteria.
- A one-page summary with the headroom conclusion.
- Test configuration appendix: flash and PSRAM layout, SPI clocks, buffer sizes, library versions, video asset details.
