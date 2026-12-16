# Demo questions and answers

Answers to four questions about the CC35xx display demo:

1. [How is CPU utilization calculated?](#1-how-is-cpu-utilization-calculated)
2. [What did we change in the TI SDK and in LVGL?](#2-what-did-we-change-in-the-ti-sdk-and-in-lvgl)
3. [Which media uses LZ4?](#3-which-media-uses-lz4)
4. [How are the frame statistics computed, with and without audio?](#4-how-are-the-frame-statistics-computed-with-and-without-audio)

Everything here describes the 16 MB demo image (`CC35_FLASH_MB=16 CC35_DEMO=1`) as of 2026-12-16. Measurements were taken on the board on the date given. Everything else was read from the code.

## 1. How is CPU utilization calculated?

**Short answer.** We measure how much of the time the application processor had nothing to run, and report the rest as busy. The panel updates the figure twice a second. It covers the 160 MHz Cortex-M33 that runs our code, including the network software on it. It does not cover the separate Wi-Fi processor or the hardware accelerators.

### How it works

1. FreeRTOS runs a special *idle task* when no other task is ready. At every task switch, the firmware checks whether the idle task is starting or stopping and adds up its time in 1 ms ticks ([idle.c](../platform/cc35xx/idle.c)).
2. Every 500 ms (250 ms while recording) the board sends two running totals: elapsed time `t` and idle time `idle_ticks`.
3. The panel subtracts the previous totals from the new ones ([protocol.py](../tools/demo_gui/protocol.py)):

   `CPU % = 100 − 100 × (idle time in the interval) / (length of the interval)`

So the large number on the Chip card is the load over the last half second, not an average since boot.

**The thread and group lists use a second measurement.** FreeRTOS also records how long each task ran, using the real-time clock. That clock counts in 8 µs units but advances about every 30 µs. Each task's share is its run time divided by the interval. Groups add up tasks by name. Because the two methods are independent, the total and the list can differ by a few points.

### What counts as busy

| Situation | Counted as |
|---|---|
| A task waits for a display transfer (DMA) | Idle, unless another task runs meanwhile |
| A task polls in a loop, as the encryption driver does in this image | Busy |
| An interrupt runs | Part of whichever task it interrupted, including the idle task |
| Flash erase | Busy. Interrupts are off during each sector erase and the CPU polls the flash. |
| Receiving and decrypting an update | Busy, shown mostly under **Wi-Fi**, because the HTTP task does this work |

### Measured on the board

| Situation | CPU busy | Date |
|---|---:|---|
| Real clip with audio, after the update check | 33% | 2026-12-06 |
| Same clip while verifying an update at 232 KB/s | 81% | 2026-12-06 |
| Cost of the panel's own measurement during playback, compared with a plain once-a-second log | about 0.5 points | 2026-12-03 |

Sources: [video-brakeout.md](ido-project_maps/video-brakeout.md), [benchmark-experiments.md](benchmark-experiments.md).

### Limits

- This is not a power figure. The processor's sleep mode is turned off in this image, so idle time is free time, not sleep time.
- Interrupts have no line of their own.
- The `idle_pct` in the result line after a clip covers the whole clip. It uses a tick counter that can miss time while interrupts are off, so after a clip with a flash erase it can read too high.

## 2. What did we change in the TI SDK and in LVGL?

**Short answer.** We changed no files in LVGL and none in the installed SDK. LVGL is the official 9.6.0 release with our configuration and our own display driver around it. For the SDK, the build makes patched copies of two source files, one for encryption and one for firmware update. Our own code replaces or bypasses a few other parts, mainly the display transfer path.

### LVGL

We compared our copy with the official v9.6.0 release. All 2,783 files have the same content; four differ only in line endings. Our copy leaves out some upstream files, and it has not changed since we imported it.

What we do around it:

| What | Why |
|---|---|
| About 50 settings changed from the template ([lv_conf.h](../config/lv_conf.h)): 26 widget types, 3 themes and 8 pixel formats off, refresh period 16 ms instead of 33 ms | Smaller image, faster refresh |
| LVGL's 64 KB memory pool and its speed-critical functions placed in internal RAM | Speed |
| Our own display port ([lvport.c](../platform/cc35xx/lvport.c)): LVGL draws one 34-row band while the previous one is sent | Matches the chip's DMA limits |
| Custom drawing for the fan, play icon, watch and music bars | Speed. The music screen went from 18.6 to 28.6 fps (2026-11-28). |
| Full-screen video bypasses LVGL completely | LVGL pauses and lends its buffers to the player |

### TI SDK (10.20.00.39)

| Kind of change | What | Why |
|---|---|---|
| Installed files edited | **None** | |
| Patched copies made at build time | **2 files.** `AESCMACXXF3.c` (AES-CMAC driver) and `psa_fwu.c` (firmware update) | CMAC: correct cleanup and locking when a message is processed in pieces. Update: only touch the two application slots, check every flash write, and recover from interrupted updates. |
| SDK functions replaced by ours | 4 Wi-Fi transport functions, 8 Wi-Fi file functions, 7 logging functions, 9 C runtime functions | Faster copies to external RAM, no file system needed, and no credentials in logs |
| Driver bypassed with direct register access | Mainly the display SPI: transmit-only DMA, continuous chip select, fast commands and bounded timeouts. Also DMA priority, audio stop and fan PWM. | TI's SPI driver also manages a receive side, which a write-only display doesn't need and which could abort transfers |
| Build configuration | SysConfig settings, custom linker layout, FreeRTOS hooks for the CPU figures | Memory placement and measurement |

The patches are in [prepare_build.py](../firmware/siv_demo/prepare_build.py). The full log, with the reason for each workaround, is [software-limitations.md](software-limitations.md).

### What an upgrade would involve

- **LVGL:** replace the folder, then recheck the configuration and the music screen, which writes directly into LVGL's drawing buffer.
- **TI SDK:** more work. Recheck the two patched files, the display driver (it depends on an internal field of TI's SPI driver), the Wi-Fi transport replacements and the linker layout. Most of the patch steps stop the build if TI's source no longer matches.

## 3. Which media uses LZ4?

**Short answer.** Video, animations and still images in our asset packs use LZ4. Audio, fonts, the built-in interface graphics and firmware updates do not. Video is compressed in horizontal bands, so the board decodes one band while it sends the previous one, and skips bands that didn't change.

| Media | LZ4 | Details |
|---|---|---|
| Full-screen video | **Yes** | Each frame is 8 separate bands |
| Video streamed from the external flash chip | **Yes** | Same format. The demo panel doesn't use this path; its **Flash** option plays from the main flash. |
| Animations in an asset pack | **Yes** | One block per frame |
| Still images and icons in an asset pack | **Yes** | One block per image |
| Audio | No | Uncompressed 16-bit PCM in the demo clips. IMA ADPCM, about 4× smaller, is also supported. |
| Fan blades, widgets, watch, music bars | No | Uncompressed data in flash, or drawn live |
| Fonts | No | Uncompressed 4-bit glyphs |
| Firmware update files | No | Encrypted and authenticated, not compressed |

For each block, the PC encoder picks one of three forms:

- **Skip:** identical to the previous frame. Nothing is stored and nothing is sent to the display.
- **LZ4:** changed, and smaller when compressed.
- **Raw:** LZ4 didn't make it smaller.

### What is in the clips

Counted directly from the pack files on 2026-12-16:

| Clip | Frames | LZ4 bands | Skipped bands | Raw bands | Video size |
|---|---:|---:|---:|---:|---:|
| `v_real` (RAM source) | 150 | 1,180 | 20 | 0 | 4.10 MB, 4.2× smaller |
| `v_new` (4-second clip built for the Flash source) | 120 | 733 | 227 | 0 | 2.33 MB, 5.9× smaller |

These ratios compare with uncompressed 16-bit pixels at 240×240. They include skipped bands. `v_real` was also denoised and reduced to 4 bits per colour before compression, which helps its ratio; `v_new` was not.

### Our own decoder

The board uses our own LZ4 decoder ([asset_lz4.c](../assets/asset_lz4.c)), written for the Cortex-M33. It reads standard LZ4 data but copies several bytes at a time. Measured on 2026-11-28 with the real clip:

| | Stock decoder | Ours |
|---|---:|---:|
| Average decode time per frame | 21.0 ms | 8.1 ms |
| Peak CPU, video only | 74–75% | 34% |
| Peak CPU, video and update check together | over 99% | 77% |

At 30 fps each frame has 33.3 ms.

### Limits

- LZ4 reduces storage and memory reads, not display traffic. A changed band is always sent at full size; only skipped bands save transfer time.
- Detailed footage compresses much less. Our hardest test clip shrank only 2.2×.

## 4. How are the frame statistics computed, with and without audio?

**Short answer.** With audio, the sound is the clock: the video follows it and can skip frames to stay in sync. Without audio, a timer is the clock: every frame is shown in order, even when the player falls behind. The time between frames is measured the same way in both cases, so those figures can be compared. "Late" can't, because it is judged against a different clock.

### What differs

| | With audio | Without audio |
|---|---|---|
| Clock | Audio samples actually played | CPU cycle timer, counted from the start of the clip |
| Frame is **late** when | It finishes after the next frame's audio position | It finishes after its own deadline |
| Falls two or more frames behind | Jumps to the current frame and counts the skipped ones | Never skips. Shows the backlog as fast as it can until it catches up. |
| Flash erase during the clip | Audio pauses, the picture holds, then both continue where they stopped | The timer keeps running, so the player has to catch up. Not yet measured on the board. |

Code: [av_player.c](../platform/cc35xx/av_player.c) and [asset_av.c](../assets/asset_av.c) with audio, [asset_player.c](../platform/cc35xx/asset_player.c) without.

### What is the same

A frame is timestamped when its last pixels have been sent to the display. The *frame gap* is the time from one timestamp to the next, on the real-time clock. If nothing in a frame changed, nothing is sent, so the firmware estimates when the frame would have finished. The frame still counts.

### What each figure on the panel means

| Figure | Meaning |
|---|---|
| **Frame rate** | Frames shown in the last interval, divided by its length |
| **p99 … ms of 33.3** | 99% of frames took no longer than this to decode and send. This is *work time* per frame, not the gap between frames. Rounded up to whole milliseconds. |
| **late** | Frames that missed their deadline in this clip, by the rules above |
| **dropped** | Gaps longer than 50 ms between frames in this clip. It does *not* count skipped frames. |
| **STILL** | How long the picture has been standing still, shown from 0.1 s |
| **longest still** | The longest gap so far in this clip, shown from 0.1 s |
| **underruns** | Times the audio output ran out of data or reported a fault |

The recorded Excel and HTML reports list gaps over 50 ms and frames actually skipped in separate columns.

### Why one figure is not enough

On 2026-12-05 we erased a whole update slot while a clip with audio was playing. The picture stood still for 17 seconds:

| Figure | Value |
|---|---:|
| Work time per frame, p99 | 26 ms |
| Frame gap, p99 | 34.8 ms |
| Late frames | 0 |
| Frames skipped | 0 |
| Audio underruns | 0 |
| Gaps over 50 ms ("dropped") | 1 |
| **Longest gap** | **17.1 s** |

Most figures look perfect, because no frame was slow: the player was waiting for the paused audio. Only the longest gap shows the freeze, which is why the panel now displays it. Erasing the slot before the clip avoids it. In three such runs on 2026-12-04, the clip played at 30 fps throughout the install, with no late or skipped frames.

### Limits

- The figures show when pixels were sent, not when the display's glass changed or when sound left the speaker.
- The 33.3 ms and 50 ms limits assume a 30 fps clip. A 15 fps clip would show every frame as "dropped".
