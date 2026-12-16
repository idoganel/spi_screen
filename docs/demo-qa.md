# Demo questions and answers

Answers to the questions we were asked about the CC35xx display demo:

1. [How is CPU utilization calculated?](#1-how-is-cpu-utilization-calculated)
2. [What did we change in the TI SDK and in LVGL?](#2-what-did-we-change-in-the-ti-sdk-and-in-lvgl)
3. [Which media uses LZ4?](#3-which-media-uses-lz4)
4. [How are the frame statistics computed, with and without audio?](#4-how-are-the-frame-statistics-computed-with-and-without-audio)
5. [What is pre-erase, and why does the screen keep updating during it?](#5-what-is-pre-erase-and-why-does-the-screen-keep-updating-during-it)
6. [Where is everything stored, and where does each thing play from?](#6-where-is-everything-stored-and-where-does-each-thing-play-from)

Everything here describes the 16 MB demo image (`CC35_FLASH_MB=16 CC35_DEMO=1`) as of 2026-12-16. Measurements were taken on the board on the date given. Everything else was read from the code.

## 1. How is CPU utilization calculated?

**Short answer.** We measure how much of the time the application processor had nothing to run, and report the rest as busy. The panel updates the figure twice a second. It covers the 160 MHz Cortex-M33 that runs our code, including the network software on it. It does not cover the separate Wi-Fi processor or the hardware accelerators.

### How it works

1. FreeRTOS runs a special *idle task* when no other task is ready. At every task switch, the firmware checks whether the idle task is starting or stopping and adds up its time in 1 ms ticks ([idle.c](../platform/cc35xx/idle.c)).
2. Every 500 ms (250 ms while recording) the board sends two running totals: elapsed time `t` and idle time `idle_ticks`.
3. The panel subtracts the previous totals from the new ones ([protocol.py](../tools/demo_gui/protocol.py)):

   `CPU % = 100 − 100 × (idle time in the interval) / (length of the interval)`

So the large number on the Chip card is the load over the last half second, not an average since boot.

### How the categories are measured (Wi-Fi, UI, Video and the rest)

The categories come from a second measurement, which times every task separately:

1. At every task switch, FreeRTOS adds the time since the previous switch to the task that was running. The time comes from the real-time clock, which advances about every 30 µs.
2. With each update, the board sends how long each task ran since the last one ([sys_stats.c](../platform/cc35xx/sys_stats.c)).
3. The panel divides each task's time by the length of the interval. That gives the thread list.
4. The panel adds up the tasks that belong together, by task name. That gives the categories (`CPU_GROUPS` in [protocol.py](../tools/demo_gui/protocol.py)).

| Category | Tasks in it | Work it includes |
|---|---|---|
| **UI** | `lvgl` | Drawing the LVGL screens. Near zero during full-screen video, because LVGL is paused. |
| **Video** | `lcd_console`, `audio` | Reading and decompressing frames, sending them to the display, and feeding the audio output |
| **Wi-Fi** | `transport`, `tcpip_thread`, `wifi`, `cme`, `eventThread`, `http`, `http_accept` | The network software, **plus** decrypting, checking and writing an update, and erasing the update slot. The `http` task does all of those. |
| **Update** | Tasks named `siv…` or `ota…` | Normally 0 in this image, because update work runs inside `http` and is counted under Wi-Fi |
| **Idle** | `IDLE` | Nothing to run |
| **Other** | Everything else: `sys_log`, `input`, `Tmr_Svc` | Telemetry, buttons and knob, timers |

So a category is the time spent in a set of tasks, not the time spent on a topic. The clearest example is an update: it appears as Wi-Fi even when the CPU is busy with encryption or flash.

The same clip in both states, measured on 2026-12-06:

| | Wi-Fi | Video | Idle |
|---|---:|---:|---:|
| While verifying an update | 46.8% | 34.4% | 16.6% |
| After the update check | 1.6% | 31.5% | 64.7% |

The large CPU number and the categories are measured independently, so they can differ by a few points.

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

**Short answer.** We changed no files in LVGL and none in the installed SDK. LVGL is the official 9.6.0 release, and it draws the interface. The fast path for video is our own code beside it, including our own LZ4 decoder: the board does not use the one that comes with LVGL. For the SDK, the build makes patched copies of two source files, one for encryption and one for firmware update. Our own code replaces or bypasses a few other parts, mainly the display transfer path.

### LVGL

We compared our copy with the official v9.6.0 release. All 2,783 files have the same content; four differ only in line endings. Our copy leaves out some upstream files, and it has not changed since we imported it.

"No files changed" does not mean we use LVGL as it comes. What we wrote or configured around it:

| What | Why |
|---|---|
| **Our own LZ4 decoder** ([asset_lz4.c](../assets/asset_lz4.c), build option `CC35_LZ4_FAST=2`, the default). LVGL also ships a stock LZ4 decoder. We don't use it for media on the board. | About 2.6× faster: 8.1 ms per frame instead of 21.0 ms. See [our own decoder](#our-own-decoder). |
| Our own video and audio players ([av_player.c](../platform/cc35xx/av_player.c), [asset_player.c](../platform/cc35xx/asset_player.c)) | Band-by-band decoding while the display transfer runs, with audio sync |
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

The board uses our own LZ4 decoder ([asset_lz4.c](../assets/asset_lz4.c)), written for the Cortex-M33, not the stock one bundled with LVGL. It reads standard LZ4 data but copies several bytes at a time. The PC tool that builds the packs does use the bundled library, so the files stay standard LZ4. Measured on 2026-11-28 with the real clip:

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
| Flash erase during the clip | Audio pauses, the picture holds, then both continue where they stopped | The clip keeps playing, but slower, because the player isn't waiting for audio and runs between sector erases. Seen on the board, [not yet measured](TODO.md). |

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

On 2026-12-05 we erased a whole 6.75 MB update slot, the longest case, while a clip with audio was playing. The picture stood still for 17 seconds:

| Figure | Value |
|---|---:|
| Work time per frame, p99 | 26 ms |
| Frame gap, p99 | 34.8 ms |
| Late frames | 0 |
| Frames skipped | 0 |
| Audio underruns | 0 |
| Gaps over 50 ms ("dropped") | 1 |
| **Longest gap** | **17.1 s** |

Most figures look perfect, because no frame was slow: the player was waiting for the paused audio. Only the longest gap shows the freeze, which is why the panel now displays it. Erasing the slot before the clip avoids it ([section 5](#5-what-is-pre-erase-and-why-does-the-screen-keep-updating-during-it)). In three such runs on 2026-12-04, the clip played at 30 fps throughout the install, with no late or skipped frames.

### Limits

- The figures show when pixels were sent, not when the display's glass changed or when sound left the speaker.
- The 33.3 ms and 50 ms limits assume a 30 fps clip. A 15 fps clip would show every frame as "dropped".

## 5. What is pre-erase, and why does the screen keep updating during it?

**Short answer.** Flash must be erased before it can be written. Pre-erase does that ahead of time instead of in the middle of an update. Most products are not in use all the time, so there are idle moments when the old image can be erased without the user noticing. When an update arrives later, it can be written immediately, even while a video plays.

Erasing takes about 10 ms per 4 KB, so the time depends on how much is erased: about 7.5 s for a 3 MB image. The demo erases the whole 6.75 MB slot, whatever the size of the image, which takes about 17 s.

The feature is ours; the SDK only provides the function that erases the slot. The screen keeps updating because the erase is done in small steps (1,649 for the whole slot), and the interface gets to run between them.

### What the SDK provides and what we added

| TI SDK | Ours |
|---|---|
| Erase one 4 KB sector, with interrupts off until it finishes | A separate erase command, `POST /ota/erase`, and the panel's **Pre-erase** button |
| `psa_fwu_clean()`: erase a whole slot, one sector after another | Preparing the slot from any state, including one left by an interrupted update. This needed a change in our patched copy of `psa_fwu.c`. |
| | Safety checks: refused while a transfer runs, while an update waits for a reboot, or during a trial, when that slot holds the version to roll back to |
| | Pausing the audio cleanly and resuming it, and recording the erase time |
| | Skipping the erase at install when the slot is already clean |

In the SDK's normal flow, the erase is part of the update, so it happens at the moment the video is playing. Code: [siv_fwu.c](../firmware/siv_demo/app/siv_fwu.c), [ota_verify.c](../platform/cc35xx/ota/ota_verify.c).

### How we got there

1. **Keep the audio running through the erase.** In November we tried larger audio buffers, and then an audio interrupt running from internal RAM. In the board tests the sound still broke up. The last version has not been tested on the board yet ([TODO](TODO.md)). The demo image doesn't use any of this ([erase-audio.md](erase-audio.md)).
2. **Move the erase.** On 2026-12-04 we showed that with the slot erased beforehand, the install no longer disturbs the video. Pre-erase turns that into a button.

| Install during a clip with audio (three runs each) | Picture stands still | Frame rate while writing |
|---|---:|---:|
| Slot erased during the clip | 17.0–17.1 s | 29.95–29.97 fps |
| Slot erased beforehand | 0 s | 29.98–29.99 fps |

The install still writes flash during the video. Those writes are short, 65 ms at most in these runs, and the player's buffering covers them.

### Why the screen keeps updating

- **The display holds its own picture.** The panel has its own image memory, so nothing goes blank when the CPU is busy. It holds only the current frame; anything that moves still needs the CPU.
- **The erase is done in small steps.** Each sector takes about 10 ms. During that time interrupts are off and no other task can run. Then interrupts come back on before the next sector.
- **The interface has priority.** The erase runs in the `http` task at priority 1. LVGL runs at priority 8, so when it has something to draw, it goes first.
- **LVGL doesn't need the audio.** Pre-erase is available only when no clip is playing, so the screen shows the LVGL interface. A clip with audio is different: it waits for the audio clock, which is paused, so it stands still for the whole erase.

**The interface does slow down.** FreeRTOS counts time in 1 ms ticks and loses ticks while interrupts are off. LVGL uses that count for its animations, so they should run in slow motion until the erase ends.

We recorded a whole-slot erase on 2026-12-05, during a clip with audio:

| Observation | Value |
|---|---|
| CPU time used by the `http` task | about 98% |
| Other tasks | Kept running between sectors |
| Telemetry set to every 250 ms, on the same tick | Arrived about every 3 s, so roughly 12× slower |

We have not recorded the interface's frame rate during a pre-erase. The slow motion is what we expect from this recording and the code.

During an erase, the panel's CPU figure goes to about 100% and the work appears under **Wi-Fi**, because the `http` task does it.

## 6. Where is everything stored, and where does each thing play from?

**Short answer.** The panel's **RAM** clip is sent over Wi-Fi into external RAM and plays from there. The **Flash** clip is part of the firmware image and plays directly from flash. In both cases the CPU decompresses into small buffers in internal RAM, and the display is fed from those.

### Where each thing plays from

| What | Stored in | Path when it plays |
|---|---|---|
| Video, panel source **RAM** (`v_real`) | External RAM (PSRAM), uploaded over Wi-Fi | PSRAM → LZ4 decode → internal RAM → display |
| Video, panel source **Flash** (`v_new`) | Main flash, inside the running firmware image | Flash, read in place → LZ4 decode → internal RAM → display |
| Audio of a clip | The same pack as its video | PSRAM or flash → 4 KB buffer in internal RAM → audio output |
| LVGL interface, fan, watch, music bars | Code, fonts and graphics in the firmware image | Drawn live into internal RAM → display |
| Saved media pack (not used by the panel) | Main flash, asset store | Copied to PSRAM at startup, then plays as RAM |
| Video from the external flash chip (not used by the panel, no audio) | Separate flash chip on its own SPI bus | Chip → 1 MB buffer in PSRAM → LZ4 decode → internal RAM → display |
| Firmware update | Arrives over Wi-Fi | 4 KB pieces in internal RAM, decrypted and checked → inactive slot in main flash |

The last step is always internal RAM because the chip's display transfer (DMA) can't read PSRAM or flash directly.

### Main flash (16 MB)

| Region | Start | Size (bytes) | Contents |
|---|---|---:|---|
| Boot sector | `0x000000` | 8,192 | Startup data |
| Bootloader, 2 copies | `0x002000` | 2 × 417,792 | TI |
| Wi-Fi processor firmware, 2 copies | `0x0ce000` | 2 × 466,944 | TI |
| Storage manifest | `0x1b2000` | 4,096 | |
| Asset store | `0x1b3000` | 1,310,720 | One saved media pack |
| Settings storage | `0x2f3000` | 131,072 | Reserved, not used |
| Key storage | `0x313000` | 40,960 | |
| **Application slot 1** | `0x31d000` | 6,754,304 | Our firmware, including the Flash clip |
| **Application slot 2** | `0x98e000` | 6,754,304 | The other version |
| Unused | `0xfff000` | 4,096 | |

One slot runs while the other receives the update. Pre-erase clears only the slot that isn't running, so the code and the Flash clip in use are never erased.

The Flash clip's pack is 3.04 MB and is part of every firmware image that includes it, so it adds to the size of the update file.

### External RAM (PSRAM, 8 MB)

| Use | Size (bytes) |
|---|---:|
| Uploaded media pack (the RAM demo pack uses 4,985,777) | up to 6,482,816 |
| Buffer for the external flash chip | 1,048,576 |
| Frame-by-frame recording for reports | 525,376 |
| Memory for Wi-Fi and the operating system | 327,680 |
| Startup area and pack header | 4,160 |

A pack in PSRAM survives a software reboot but not a power cycle.

### Internal RAM

| Use | Size (bytes) |
|---|---:|
| Display buffers: 2 in fast memory (default), 2 in normal memory | 4 × 16,320 |
| LVGL memory pool | 65,536 |
| Audio buffer, about 23 ms at 44.1 kHz | 4,096 |

Details: [siv-ota.md](siv-ota.md#flash-map), [memory-layout.md](ido-project_maps/memory-layout.md), [memory-map.md](memory-map.md).
