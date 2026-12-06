# Video pipeline breakout: where the pixels come from and what a press does on the CC35

Written for: Ido, to explain the board side of the demo (video, flash, OTA) to people who will question it.

How this was made: read from the firmware source, and cross-checked against one recorded board session (`build/logs/session_2026-12-06_142413`, firmware 0.5.0.4, 16 MB product image). Nothing here was run by me. Every claim is tagged:

- **[code]** read in the source.
- **[measured]** seen in the recorded session or in a committed benchmark doc.
- **[inferred]** my reasoning from code, not observed. Treat as a question to check.

Companion: [gui-brakeout.md](gui-brakeout.md) covers what the panel sends and shows. This file covers what the board does.

---

## 1. One frame, end to end

```mermaid
flowchart LR
    subgraph SRC["Source (panel picks one)"]
        direction TB
        RAM["RAM<br/>pack in PSRAM<br/>0x60001040"]
        FLASH["Flash<br/>clip built into the app image<br/>(.asset_flash, read in place)"]
        OTHER["xflash, store<br/>(panel never picks)"]
    end
    subgraph CPU["CPU: console task, priority 8"]
        direction TB
        S1["1. read 12-byte block record<br/>codec, size, offset"]
        S2{"2. codec?"}
        SK["SKIP<br/>nothing to do"]
        RW["RAW<br/>memcpy"]
        LZ["LZ4<br/>own M33 decoder"]
        S3["3. decode into the free buffer"]
        S4["4. wait for previous DMA,<br/>then start this band"]
        S1 --> S2
        S2 --> SK
        S2 --> RW
        S2 --> LZ
        RW --> S3
        LZ --> S3
        S3 --> S4
    end
    subgraph MEM["DTCM (.dtcm_dma)"]
        direction TB
        B0["buffer 0<br/>16,320 B"]
        B1["buffer 1<br/>16,320 B"]
    end
    subgraph WIRE["Wire"]
        direction TB
        DMA["DMA job<br/>one band, 8-bit frames"]
        SPI["SPI1, 40 MHz"]
        DMA --> SPI
    end
    PANEL[("ST7789<br/>keeps its own GRAM")]

    RAM -->|"CPU reads"| S1
    FLASH -->|"CPU reads"| S1
    OTHER -.-> S1
    SK -.->|"band not sent"| PANEL
    S3 -->|"decoded bands alternate<br/>between the two buffers"| B0
    S3 --> B1
    S4 --> DMA
    B0 -->|"DMA reads the buffer<br/>the CPU is not writing"| DMA
    B1 --> DMA
    SPI --> PANEL
```

Reading the diagram: the two buffers alternate. While the DMA sends band N-1 from one buffer, the CPU decodes band N into the other. A SKIP band is never decoded or sent, so the panel keeps showing the last pixels it received there. DMA only ever reads DTCM, because it cannot read flash or PSRAM.

### 1.1 Source: three different places

| Panel button | Board command | `entry->data` points at | Written by |
|---|---|---|---|
| Clip from **RAM** | `ASSET SRC psram` | PSRAM, `0x60001000 + 64 B` ([asset_runtime.h](../../assets/asset_runtime.h)) | `POST /pack` from the PC (panel does it automatically if PSRAM has no valid pack) |
| Clip from **Flash** | `ASSET SRC flash` (reported as `src=builtin`) | `asset_flash_begin..end`, a section inside the app image | the firmware build: [embed_assets.py](../../tools/embed_assets.py) `.incbin`s the pack, placed by [cc35xx_freertos.cmd:109](../../firmware/cc35xx/cc35xx_freertos.cmd#L109) |

**[code]** The built-in clip is not copied anywhere. It sits in the `FLASH` region next to `.text`, and the decoder reads it in place. The section is excluded from the 4 MB lite image (`#ifndef CC35_OTA_LITE_VENDOR_KIB`), so only the 16 MB build has it.

**[code]** The chip's host DMA cannot read flash or PSRAM (AGENTS.md rule 7). So for both sources the CPU does every read. DMA only ever sees DTCM.

**[code]** Two more sources exist and the panel never selects them: the internal flash *store* (`ASSET SAVE`, restored at boot) and *xflash* (external SPI NOR, streamed through a PSRAM ring by the `xstream` task).

**[inferred]** "Flash" playback is execute-in-place through the flash cache. Supported by [chip-limits #16](../chip-limits.md) ("XIP instruction fetches"), which says code runs from the same flash. Cache hit rate and flash read speed during playback were not measured here.

### 1.2 The pack: no frame buffer anywhere

**[code]** [asset_pack.c](../../assets/asset_pack.c). A video is stored as 240x240 RGB565, cut into **8 bands of 34 rows** (16,320 B; the last band is 2 rows, 960 B). Every (frame, band) has one 12-byte record: `codec, size, offset`. Codec is one of:

| Codec | Meaning | Cost on the CPU |
|---|---|---|
| `SKIP` (0) | band unchanged since the last frame. Nothing decoded, nothing sent. The panel keeps what is in its own GRAM. | ~0 |
| `RAW` (2) | stored uncompressed | `memcpy` 16 KB |
| `LZ4` (1) | compressed, only used when smaller than raw | the decoder, below |

Pixels are stored **already in wire byte order** (high byte first). That is why no byte-swap pass is needed and the DMA can use 8-bit frames.

The pack has a whole-pack CRC, a CRC per entry, and every block is bounds-checked when the pack is opened ([asset_pack_open](../../assets/asset_pack.c)). A pack that fails any check is refused. So a corrupt upload cannot reach the decoder.

### 1.3 Decode

**[code]** `asset_block_decode` ([asset_pack.c](../../assets/asset_pack.c)):

- `SKIP`: return.
- `RAW`: `memcpy` into the buffer.
- `LZ4`: `ASSET_LZ4_DECODE`. On the product image `CC35_LZ4_FAST=2` (makefile), so this is the project's own M33 decoder, [asset_lz4.c](../../assets/asset_lz4.c). The 4 MB lite image uses stock LZ4 (`LZ4_decompress_safe`).

**[measured]** `ASSET AV` result of today's run: `video_decode_us_avg/max=8785/11078`. That is the CPU time to decode a whole 8-band frame, average and worst. The ROADMAP VP1b row claims 8.1 ms (own decoder) against 21 ms (stock) on the real clip. Today's 8.8 ms is consistent with that.

### 1.4 DTCM and the wire

**[code]** [lcd_buffers.c](../../platform/cc35xx/lcd_buffers.c) has two sets of two buffers: one in DMEM, one in DTCM (`.dtcm_dma`). The default `CC35_VIDEO_XFER=host8` picks the DTCM set (`lcd_buffers_get(..., CC35_VIDEO_XFER == 1, ...)`).

**[code]** [st7789_dma_plan](../../platform/cc35xx/st7789_math.c#L52): wire-order data in DTCM is sent directly, no staging copy, with 8-bit SPI frames. Anything in flash or PSRAM, or native-order DTCM, is staged by the CPU into DMEM first.

**Why 8-bit and DTCM:** 16-bit SPI DMA from DTCM zeroes every other word on this chip (AGENTS.md rule 7). The other option, 16-bit from DMEM (`host16dmem`), is marked "panel shows only the first frame, not usable" in the makefile.

**[code]** The SPI job limit is 16,383 bytes, so one band (16,320 B) is exactly one DMA job.

### 1.5 Overlap: why it fits in 33 ms

**[code]** [asset_playback.c](../../assets/asset_playback.c) and the same pattern in [av_player.c](../../platform/cc35xx/av_player.c#L168): band N is decoded into the free buffer **before** waiting for band N-1's DMA to finish. Then `wait`, then `send`, then swap buffers.

**[measured]** Per frame: decode 8.8 ms of CPU, SPI wait 15.2 ms, in a 33.3 ms budget. Wire throughput 3.4 MB/s of 5.0 MB/s possible. Whole-board idle 54% (`idle_pct=54` in `ASSET AV`).

### 1.6 Nothing writes flash while a clip plays

**[code]** The play loops ([av_player.c](../../platform/cc35xx/av_player.c), [asset_playback.c](../../assets/asset_playback.c), the loop in [asset_player.c](../../platform/cc35xx/asset_player.c)) contain no flash or xflash calls: memory reads and DMA only. Flash is only written by (a) an OTA *install*, (b) `ASSET SAVE`, which stages a request and resets 2 s later so it runs at boot before the radio, (c) an xflash upload. The panel's RAM upload (`POST /pack`) writes **PSRAM**, not flash.

### 1.7 LVGL and the video share the same buffers

**[code]** `lcd_buffers_claim()` gives the two DTCM buffers to exactly one owner (`LVGL` or `BENCH`). `ASSET PLAY` calls `lvport_asset_pause()`, which drains LVGL and releases its claim, then the player claims them ([lvport.c:349](../../platform/cc35xx/lvport.c#L349), [asset_player.c](../../platform/cc35xx/asset_player.c) near `lcd_buffers_claim(LCD_BUFFERS_BENCH)`). That is why the fan UI stops during video. The panel also sends its own `LV PAUSE` first; the board is then already paused, and `ASSET PLAY` returns it to that paused state. The panel sends `LV RESUME` afterwards.

---

## 2. Two different play loops

This matters for the two highlight buttons. There are two separate loops, chosen by whether audio is used.

| | **With audio** ([av_player.c](../../platform/cc35xx/av_player.c)) | **Silent** (`noaudio`, loop in [asset_player.c](../../platform/cc35xx/asset_player.c)) |
|---|---|---|
| Chosen when | clip has a `<clip>_audio` entry and `noaudio` was not sent | `ASSET PLAY <clip> N noaudio`, or the clip has no audio |
| Clock master | the **I2S sample position** | a CPU-cycle deadline: frame k is due at `k * 1e6 * den / num` microseconds |
| If the CPU falls behind | **skips frames** to catch up and counts `dropped` | **never skips**; sends every frame, counts `late` |
| If nothing is due | `vTaskDelay(1 ms)` and re-check | `vTaskDelay` until ~1 ms before the deadline, then spins |
| Result line | `ASSET AV ... late dropped underruns min_ring offset_ms ...` | `ASSET PLAY ... late achieved_fps ...` |

```mermaid
flowchart TB
    subgraph AV["With audio: av_player.c"]
        direction TB
        A1["read I2S sample position"] --> A2{"asset_av_due:<br/>which frame's slot<br/>has started?"}
        A2 -->|"none yet"| A3["vTaskDelay 1 ms"] --> A1
        A2 -->|"next frame"| A4["decode + send 8 bands"]
        A2 -->|"2+ frames ahead"| A5["dropped += gap<br/>jump to that frame"] --> A4
        A4 --> A6["asset_av_present:<br/>late if audio already past the slot"] --> A1
    end
    subgraph SIL["Silent: loop in asset_player.c"]
        direction TB
        S1["decode + send 8 bands<br/>(every frame, in order)"] --> S2{"past this frame's<br/>CPU-clock deadline?"}
        S2 -->|"yes"| S3["late += 1"] --> S5
        S2 -->|"no"| S4["vTaskDelay, then spin<br/>until the deadline"] --> S5
        S5["next frame"] --> S1
    end
    AUD[("I2S audio clock")] --> A1
    CLK[("CPU cycle counter")] --> S2
```

**[code]** AV loop, [asset_av_due](../../assets/asset_av.c): given the audio position `samples`, returns the frame whose slot has started. If that is more than one frame ahead of `next`, the difference is added to `dropped` and the loop jumps. `asset_av_band` rebuilds each band from the last non-SKIP block, so a skipped frame still leaves a correct picture.

**[code]** `asset_av_present`: a frame counts **late** if the audio had already passed the end of its slot when it was presented.

**[code]** Silent loop reports `dropped` as the constant `0` to the stats ([asset_player.c:386](../../platform/cc35xx/asset_player.c#L386), `sys_stats_video(..., late, 0, ...)`).

**What it means for the panel:** **[code]** the panel's "dropped" is **not** the board's `dropped` counter in either mode. The live tile adds `sample.dropped`, and [protocol.py:114](../../tools/demo_gui/protocol.py#L114) fills that slot from the `over50` delta (frame gaps over 50 ms). The summary line after a play reads `over50` from the play result ([workers.py:1093](../../tools/demo_gui/workers.py#L1093)). So the tile works the same for the silent loop. What the panel never shows is the board's own `dropped` (frames skipped to follow the audio clock), which exists only in the AV result line.

**Plain `Video` button:** it sends `ASSET PLAY <clip> 1` with no `noaudio`, so it plays **with** audio whenever the clip has an audio entry.

### Audio, briefly

**[code]** [asset_audio.c](../../assets/asset_audio.c): audio is a separate pack entry named `<video>_audio`, stored as PCM16 or IMA ADPCM, one block per video frame. It is decoded by the CPU **in the I2S refill callback**, in the `audio` task (priority 9), `AUDIO_I2S_FRAMES=256` per block, ring of **4 blocks** (`audio_ring=4` in `BENCH INFO`).

**[inferred]** At 44.1 kHz a 256-frame block is 5.8 ms, so the ring holds about 23 ms (about 46 ms at 22.05 kHz). That is shorter than one sector erase's masked-interrupt window (26-46 ms, chip-limits #8), which is why the install pauses audio for the erase instead of trying to keep it playing (section 5).

---

## 3. Who runs what: tasks and priorities on the product image

**[code]** Product builds with `CC35_MEDIA_PRIO=2` ([makefile](../../firmware/cc35xx/makefile), comment in [bringup.h:5](../../platform/cc35xx/bringup.h#L5)). Higher number wins.

```mermaid
flowchart LR
    subgraph P9["Priority 9"]
        AUD["audio<br/>I2S refill + decode"]
    end
    subgraph P8["Priority 8"]
        CON["lcd_console<br/>ASSET PLAY: decode + SPI send"]
        LV["lvgl (paused in a play)"]
        EV["eventThread<br/>SDK Wi-Fi events"]
    end
    subgraph P7["Priority 7"]
        TR["transport<br/>SDK Wi-Fi receive"]
        TC["tcpip_thread<br/>lwIP"]
    end
    subgraph P4["Priority 4"]
        SL["sys_log<br/>SYS t= stream"]
    end
    subgraph P1["Priority 1"]
        HT["http<br/>OTA verify / install runs here"]
    end
    AUD --> CON --> TR --> SL --> HT
```

Read it left to right as "preempts". The chain is a simplification: tasks at the same priority time-slice. The point is that `http` is last, so the update only gets what the others leave.

| Priority | Task | What it does here |
|---|---|---|
| 9 | `audio` | I2S refill and audio decode |
| 8 | `lcd_console` | the console and **`ASSET PLAY` itself** (decode and SPI send run here) |
| 8 | `lvgl` | paused during a play |
| 8 | `eventThread` | SDK Wi-Fi events (SDK value, checked in `control_cmd_fw.h`) |
| 7 | `transport` | SDK Wi-Fi receive path (SDK value, checked in `init_host.h`) |
| 7 | `tcpip_thread` | lwIP (from the comment in `bringup.h`, not checked in the lwIP source) |
| 4 | `sys_log` | the `SYS t=` and `SYS TASKS` stream |
| 1 | `http` | **the OTA verify/install runs here** ([web.c](../../platform/cc35xx/web.c) `web_client_task`) |

The "V5" experiment (media at 8-9, above the SDK receive path at 7) is what made the video immune to the verify: dropped frames under verify went from 78-94 per run to 0 ([benchmark-experiments.md V5](../benchmark-experiments.md#v3--v5--v10--v3-board-2x-2026-11-27)). The earlier V3 step (media only at 2) still dropped 28-61, because every received packet in the priority-7 SDK threads preempted the decoder.

Consequences, **[inferred]** from those numbers:

- Video and audio always preempt the update. The update only gets the CPU the media tasks leave free. This is the "V5" experiment ([benchmark-experiments.md](../benchmark-experiments.md)): moving media above the SDK receive path took dropped frames under OTA to 0.
- The update is also below the Wi-Fi receive threads, so the packets still arrive. The cost shows up as fewer KB/s, not as lost video.

**HSM in polling mode:** **[code]** `CC35_HSM_BLOCKING=0` ([makefile:194](../../firmware/cc35xx/makefile#L194)), so [siv_hsm_open](../../firmware/siv_demo/siv_hsm.c#L253) opens the AES drivers with `RETURN_BEHAVIOR_POLLING`. The SDK's `HSMXXF3_waitForResult` then calls `HSMSAL_WaitForResultPolling` instead of sleeping on a semaphore, so the `http` task busy-waits while the security module works on a chunk. I did not read the body of `HSMSAL_WaitForResultPolling`, only that this is the branch taken. The benchmark record (below) shows this busy-wait is **not** the main CPU cost.

**[measured]** Per-task CPU from the same session (`tasks` rows, mean over the window):

| Task | Before verify (3 rows) | **During verify (23 rows)** | After verify (56 rows) |
|---|---:|---:|---:|
| `lcd_console` (video) | 28.7% | 27.8% | 25.8% |
| `audio` | 5.8% | 6.6% | 5.7% |
| `http` (verify) | ~0 | **26.7%** | ~0 |
| `transport` (Wi-Fi receive) | 0.6% | 14.1% | 0.6% |
| `tcpip_threa` | 0.2% | 5.0% | 0.2% |
| `IDLE` | 61.9% | **16.8%** | 64.7% |

The video and audio tasks keep their share. The verify's extra ~46% comes from `http` plus the two network threads, and it all comes out of idle. What I cannot split is how much of the `http` 26.7% is the polling wait and how much is receive and copying. So "it spins" is the code reading, and the measurement only shows the total.

**Was polling ever tested against blocking? Yes, and blocking did not win.** [benchmark-experiments.md V2](../benchmark-experiments.md#v2-hsm-blocking-instead-of-polling-cc35_hsm_blocking1), board #2X, 2026-11-27, 3 runs per row, same image apart from the flag:

| Scenario | Polling (V1) | Blocking (V2) |
|---|---|---|
| B3 verify only, uncapped: verify KB/s | 577-586 | **534-564** (about 5% slower) |
| B3 uncapped: peak CPU / avg idle | 98-99% / 8-9% | 98% / 10-12% |
| T1 (video) at 250 cap: dropped frames per run | 78-94 | 87-102 (no better) |
| T1 uncapped: verify KB/s | 395-401 | **380-385** |
| T2 (video + audio) uncapped: verify KB/s | 352-357 | **323-340** |
| T2 at 250 cap: dropped frames | 59-62 | 46-58 (modestly fewer, and still far from 0) |

What the doc concludes, and what I take from it:

- **Blocking was expected to free CPU for the video. It didn't.** CPU load stayed the same, so the verify's CPU time "is *not* spent waiting on the HSM". It is the driver's per-operation setup (token build, mailbox, key load, twice per chunk), the SIV code, and the Wi-Fi receive copies. Blocking "would only free time that wasn't being spent".
- **Blocking was slower uncapped** by about 5%, which the doc attributes to wake-up latency (interrupt, semaphore, task switch for each of the two HSM operations per chunk).
- **What the numbers support:** polling gave the same or slightly better verify speed than blocking, uncapped. For video at the cap, blocking made no difference in T1 (87-102 vs 78-94 dropped) and a modest one in T2 (46-58 vs 59-62). Neither came close to 0. So the data does not show polling giving better *video*, only better or equal *verify speed*.
- **What actually fixed the video was priority (V3, then V5),** not the HSM wait mode. V5 took dropped frames under verify from 78-94 to 0 ([benchmark-experiments.md:321](../benchmark-experiments.md#v3--v5--v10--v3-board-2x-2026-11-27)).
- **Not tested:** blocking **on top of V5** (media priority 2). V4 (blocking plus media priority 1) was tested and equalled V3. The V5 soak ran with polling. So there is no measurement of blocking with today's priorities.

**Reading the `http` task's 26.7%:** because blocking did not lower CPU load in V2, the HSM wait is not the main cost. Most of that 26.7% is real work (HSM driver setup per operation, the SIV code, receive copies), not idle spinning. This is the benchmark doc's conclusion, not something I measured separately.

---

## 4. What happens when you press "Video + audio + update"

Real timeline from `session_2026-12-06_142413`, play 1 (clip `v_real`, 5 s long, 150 frames, 6 loops; update file 1,775,904 B, cap 250 KB/s):

```mermaid
sequenceDiagram
    participant P as Panel (PC)
    participant C as lcd_console task (prio 8)
    participant A as audio task (prio 9)
    participant H as http task (prio 1)
    participant W as Wi-Fi threads (prio 7-8)
    participant L as ST7789 panel

    P->>C: ASSET SRC psram, ASSET LIST
    P->>C: SYS RESET, LV PAUSE, TRACE ON
    P->>C: ASSET PLAY v_real 6
    C->>A: audio_i2s_start
    loop each 33 ms frame
        A-->>C: sample position
        C->>L: 8 bands via DMA
    end
    Note over P: waits about 1 s after the first frames
    P->>W: POST /ota/verify?rate=250
    W->>H: body bytes (token bucket caps 250 KB/s)
    loop each 4 KiB chunk
        H->>H: HSM decrypt + tag check, then wipe
    end
    H-->>P: JSON result, ok (7.66 s)
    C-->>P: ASSET AV v_real frames=900 late=0 ...
    P->>C: LV RESUME, TRACE DUMP
```

Order is from [workers.py `play()`](../../tools/demo_gui/workers.py#L972). Only the rows with a time were read from the journal (`counters_reset`, `play_start`, `update_start`, `update_result`, `play_result`). The others have no journal event, so no time.

| t (s) | Where | Event |
|---|---|---|
| before | panel to board | `ASSET SRC psram`, `ASSET LIST` (checks the clip and its audio exist; uploads the pack first if PSRAM has none) |
| 20.25 | panel to board | `SYS RESET`: zeroes frame, audio, SPI, HTTP counters (`counters_reset`) |
| after 20.25 | panel to board | `LV PAUSE`, `TRACE RESET`, `TRACE ON` |
| 20.45 | panel to board | `ASSET PLAY v_real 6` (`play_start`) |
| about 1 s later | board | the panel sees the first video frames in the stream, then waits one more second |
| 21.86 | panel to board | `POST /ota/verify?rate=250` (`update_start`) |
| 29.61 | board to panel | verify result, `ok`, 7.66 s (`update_result`) |
| 50.55 | board to panel | `ASSET AV v_real frames=900 late=0 dropped=0 underruns=0 ...` (`play_result`), 30 s after start |
| after | panel to board | `LV RESUME`, `TRACE OFF`, `TRACE DUMP` |

### 4.1 On the board, in order

1. **`ASSET PLAY` takes over the console.** The console task is now inside the play loop for the whole 30 s. The panel cannot send other commands. The telemetry still arrives because it comes from the separate `sys_log` task.
2. **Pack and clip.** `asset_pack_find` finds `v_real`, `asset_audio_find` finds `v_real_audio`, so the AV loop is chosen.
3. **Audio starts first** (`audio_i2s_start`). The video loop then follows the audio clock: each pass reads `audio_i2s_position()`, asks `asset_av_due` which frame is due, and sleeps 1 ms if none is.
4. **Per frame:** the 8-band decode-and-send from section 1, about 8.8 ms of CPU and 15 ms of SPI wait.
5. **Looping:** audio is one continuous stream across all 6 loops (the source callback wraps), so there is no stop and restart of I2S at the loop point. The panel raises the loop count if the update would outlast the clip ([workers.py:1012](../../tools/demo_gui/workers.py#L1012)); here 6 loops is enough.

### 4.2 The verify, in parallel, on the `http` task

**[code]** [ota_verify_http](../../platform/cc35xx/ota/ota_verify.c#L215):

1. Guards. It refuses with HTTP 409 if another transfer is active, Wi-Fi is down, a pack upload is in progress, or the OTA state does not allow it.
2. Opens the security module (HSM) the first time.
3. Loop, 4 KiB chunk at a time (a chunk record is a 16-byte SIV tag followed by the ciphertext):
   - **Receive.** Reads up to 1,460 bytes per `lwip_recv`, but only when the **token bucket** allows it. If the bucket is empty the task `vTaskDelay`s. The bucket refills in real time at `rate` KB/s. So the **250 KB/s cap is enforced on the board**, not just by the PC.
   - **Decrypt and check.** [siv_update_open](../../firmware/siv_demo/core/siv_update.c): AES-SIV through the HSM (CMAC over the container header, the chunk position and the data, plus CTR). A wrong tag gives `reason:"tag"` and the buffer is wiped.
   - **Wipe.** `siv_wipe` clears the plaintext. In verify mode nothing is written anywhere.
4. Ends with a JSON result, a console line `OTA DATA verify {...}`, and HTTP 200.

**[measured]** Result of that run: `chunks 434, bytes 1,775,904, ms_total 7,660, ms_recv 3,367, ms_crypto 3,894, slowest_chunk_us 48,875, kb_s 231, stalls 9`. `stalls` is the number of chunks whose crypto took longer than 33.3 ms ([siv_ota.c:90](../../common/ota/siv_ota.c#L90)).

**[inferred]** `ms_crypto` is wall time, so it includes the moments the video task preempted the verify. The 48.9 ms slowest chunk is therefore not pure crypto cost.

### 4.3 What it cost the video

**[measured]** Same session, samples by window (`before` is only 3 samples, `after` is 56):

| Window | fps (mean) | Late / dropped / underruns | Worst frame gap | Board CPU | Wi-Fi group | Video group | Idle |
|---|---:|---|---:|---:|---:|---:|---:|
| Before verify | 30.8 | 0 / 0 / 0 | 34.5 ms | 38% | n/a | n/a | n/a |
| **During verify** | 29.9 | 0 / 0 / 0 | 34.9 ms | **81%** | 46.8% | 34.4% | 16.6% |
| After verify | 30.1 | 0 / 0 / 0 | 34.6 ms | 33% | 1.6% | 31.5% | 64.7% |

Receive rate during the verify: 232 KB/s average (202 to 257).

**What the table shows:** the video and audio are untouched. The cost of the update is paid entirely out of idle time.

**What it doesn't show:** whether a different clip or a heavier load would hold. It is one clip, one run, and the same picture was seen in two plays in that file.

### 4.4 The cap is the bottleneck

**[inferred]** At 250 KB/s, 1,775,904 B takes at least 7.1 s. It took 7.66 s. So the cap, not the CPU, sets the transfer time at this setting. Without the cap, the older benchmark runs reached about 300-400 KB/s depending on priority settings ([benchmark-experiments.md](../benchmark-experiments.md), "T1, none" rows). The panel's cap exists to leave CPU for the video.

---

## 5. What happens with "Video + update" (silent)

Same steps as section 4, with these differences:

| | Video + audio + update | Video + update |
|---|---|---|
| Command | `ASSET PLAY v_real N` | `ASSET PLAY v_real N noaudio` |
| Loop | AV loop, audio is the clock | silent loop, CPU deadline is the clock |
| I2S / `audio` task | running | never started |
| Board's own `dropped` counter | counts frames skipped to catch up | **always 0** (hard-coded). The panel does not show this counter in either mode; its "dropped" is `over50`. |
| Frame pacing if starved | skips ahead | slips late, sends every frame |
| Panel summary ends with | `audio OK` or `N audio gaps` | `audio off` |

**[code]** The verify itself is identical: same route, same cap, same crypto, same `http` task.

**[inferred]** Because the silent loop spends its spare time in `vTaskDelay` and a short spin, its CPU profile differs slightly from the AV loop. I have no recorded silent run to compare. `build/logs` has none.

**Panel guard:** if the firmware rejects `noaudio`, the panel disables this button for the connection ([workers.py:1065](../../tools/demo_gui/workers.py#L1065)).

---

## 6. If they ask: "what about a real install during the video?"

The panel's highlights only **verify**. An install during video is a separate bench, so know both what the code does and what was measured.

### 6.1 The install sequence on the board

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Transfer: POST /ota/install
    Transfer --> Erasing: chunk 0 checked, audio paused, whole slot erased
    Erasing --> Writing: psa_fwu_start done, audio resumed
    Writing --> Writing: next chunk: decrypt, check tag, then write
    Writing --> Failed: bad tag or write error
    Failed --> Idle: slot cleaned
    Writing --> Staged: psa_fwu_finish + psa_fwu_install
    Staged --> Trial: POST /ota/reboot, boots new image
    Trial --> Accepted: Accept, psa_fwu_accept, reboot
    Trial --> RolledBack: Rollback, psa_fwu_reject, reboot
    Accepted --> [*]
    RolledBack --> [*]
```

**[code]** Same `ota_verify_http` path with `install=1`, plus a firmware-update writer ([siv_fwu.c](../../firmware/siv_demo/app/siv_fwu.c)):

1. Chunk 0 is decrypted and checked, and its manifest is validated.
2. `siv_fwu_start`: **`siv_app_flash_pause()`** pauses the audio task, starts the erase counter, then `psa_fwu_clean()` **erases the entire inactive slot**, then `psa_fwu_start()`. Then `siv_app_flash_resume()` resumes the audio.
3. Every later chunk: decrypt and check **first**, then `psa_fwu_write()`. A tampered chunk is never written. But earlier chunks already were, so a late tamper leaves a partly written slot that is rejected and cleaned.
4. `psa_fwu_finish()`, then `psa_fwu_install()`, which marks the new image to boot. The board reports `staged:true` and waits.
5. **Reboot** button: `POST /ota/reboot` returns 202, waits 250 ms, calls the SDK reboot. The image boots in **trial**.
6. **Accept** or **Rollback**: `psa_fwu_accept()` or `psa_fwu_reject()`, then another reboot. Guards ([siv_fwu.c](../../firmware/siv_demo/app/siv_fwu.c) `siv_fwu_accept_reason`): the same major version, and rollback protection off.

### 6.2 What it does to the picture

**[code]** The erase is one blocking SDK call per sector, each masking interrupts for 26-46 ms ([chip-limits #8](../chip-limits.md)). The audio is paused, so the audio position stops advancing. The AV loop only presents a frame when the audio says one is due, so **the video stops with it**.

**[measured]** [benchmark-experiments.md:769](../benchmark-experiments.md#L769), board #2X, 3 runs each:

| | Erase inside the video | Slot pre-erased before the video |
|---|---|---|
| Still picture | **17.0-17.1 s** | 0 |
| Install total | 40-42 s | 25-34 s |
| fps while writing | 29.95-29.97 | 29.98-29.99 |
| Late / dropped / underruns | 0 / 0 / 0 | 0 / 0 / 0 |
| Longest single flash write | 38-65 ms | 44-58 ms |

Two things people get wrong here:

- The write phase is clean either way. Only the erase freezes.
- **The freeze shows 0 late and 0 underruns**, because nothing ran late: the audio clock stopped. The gap metric sees it, and the table's "dropped" column in [benchmark-experiments.md](../benchmark-experiments.md) is a different count (the board's own `dropped`), also 0. The length comes only from `held_ms` / `erase_ms` (GAP1; the 2026-12-05 run reported `held_ms=17147`).

**The pre-erase trick:** install a deliberately tampered file first. The board erases the slot, rejects chunk 1 and cleans the slot back to `READY`. The real install then starts with `ms_start=0`. No firmware change needed ([benchmark-experiments.md](../benchmark-experiments.md)).

### 6.3 If they ask "does the Flash clip survive an install?"

Honest answer: **not tested.** The built-in clip is read from the same flash that the erase hits, and [chip-limits #16](../chip-limits.md) says to treat flash reads as unavailable during a sector erase. **[inferred]** Since interrupts are masked for the whole sector call, nothing else would run then anyway, so I would expect the same 17 s hold as the RAM source. But no recorded run of an install with `src=builtin` exists in `build/logs` or in the benchmark doc.

---

## 7. Quick answers

| Question | Answer |
|---|---|
| Where does the video play from? | RAM source: a pack in PSRAM, uploaded over Wi-Fi. Flash source: a clip built into the app image in main flash, read in place. |
| Is it LZ4? | Per band, one of SKIP / RAW / LZ4. LZ4 is decoded on the M33 by our own decoder (product image), 8.8 ms of CPU per frame. |
| Does anything write flash during playback? | No. |
| Why DTCM? | DMA can't read flash or PSRAM. DTCM is the fast RAM DMA can read, as long as SPI frames are 8-bit. |
| Why 8 bands of 34 rows? | One band is 16,320 B, just under the SDK's 16,383 B DMA job limit. |
| What keeps the video smooth while the update runs? | Priorities: video 8 and audio 9 against the update at 1, with the update paced by a 250 KB/s cap on the board. Measured 0 late, 0 dropped, 0 underruns. |
| What does the update cost? | Idle CPU: 65% free before, 17% free during. Not frames. |
| Does Video + update install? | No. Both highlights only verify. |
| What does an install do to the video? | Freezes it for ~17 s during the slot erase, unless the slot is pre-erased. |
| Why do the late and underrun counters stay 0 during the freeze? | Audio is the clock and it is paused, so nothing is late. The panel's "dropped" tile (gaps over 50 ms) does catch it: one gap, however long. Only `held_ms` and `erase_ms` give the length. |

## 8. Not checked

- Flash read speed and cache behaviour during Flash-source playback.
- A recorded **silent** play and a recorded **Flash-source install**.
- lwIP's real thread priority (used the comment in `bringup.h`).
- The `http_accept` and `cme` task priorities.
- xflash streaming (`xstream` task, the PSRAM ring) and the `video_prefetch` option (off by default).
- Only one recorded session (two plays of the same scenario) backs the section 4.3 table. I did not compare it with the other sessions in `build/logs`.
- The panel's `Stop` path (`POST /asset/stop`) was read only at the flag level (`asset_service_stop_requested`), not traced through the audio fade.
