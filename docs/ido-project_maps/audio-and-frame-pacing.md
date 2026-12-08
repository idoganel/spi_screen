# How audio sets the pace for video

[Project map](README.md) · [Video pipeline](video-pipeline.md) · [Telemetry and benchmarks](telemetry-and-benchmarks.md)

The board exposes two ways to pace the same band-based video. When a clip has an audio track, the A/V player uses the sample position of the I2S output to decide when to show each frame. A silent play sends every frame on a schedule derived from the CPU cycle timer. Both players use the same display buffers and ST7789 driver. [Player dispatch and silent loop](../../platform/cc35xx/asset_player.c#L397) · [A/V loop](../../platform/cc35xx/av_player.c#L100)

## How the pack stores audio

A video entry such as `v_real` can have a separate audio entry named `v_real_audio` in a version-2 pack. It has the same frame count and frame rate as the video, with one independently decodable audio block per video frame. Every audio block stores signed 16-bit PCM samples or IMA ADPCM, a compressed representation built from a starting predictor and a sequence of small sample changes. The converter can resample the source to 22,050 or 44,100 sample frames per second, choose mono or stereo, and pad or trim it to fit the encoded video. The current audio entry is limited to five seconds and 150 blocks. Looping reuses that short clip. [Audio format and converter](../audio.md#format-and-conversion) · [Audio validation and decode](../../assets/asset_audio.c#L33)

A **sample frame** contains one sample per channel. For frame index `n`, the audio block starts at sample frame `floor(n × sample_rate × fps_den / fps_num)`. Each block runs up to the next computed boundary, which prevents a rounded samples-per-frame value from drifting over time. At 30 fps and 44.1 kHz the spacing is exactly **1,470 sample frames**, or 33⅓ ms. For stereo PCM16 that block has 5,880 B of audio payload. [Audio position math](../../assets/asset_audio.c#L33)

## What happens after Play

```mermaid
flowchart LR
    P["Audio entry in the pack"] --> A["Audio task decodes or copies PCM"]
    A --> R["Stereo PCM buffers in DMEM"]
    R --> I["I2S peripheral and its DMA"]
    I --> S["I2S DAC and audio output"]
    I -->|"DMA completion"| C["Estimated audio sample position"]
    C --> V["Console task chooses a video frame"]
    V --> L["SPI1 transfers the changed bands"]
```

1. **The console starts the player.** `ASSET PLAY v_real 1` chooses A/V playback if the selected mapped pack contains the matching track. `ASSET PLAY v_real 1 noaudio` forces silent playback. A clip with no audio partner also takes the silent path. External-flash streaming has a video-only implementation. [Console play dispatch](../../platform/cc35xx/asset_player.c#L397) · [External source rules](../../platform/cc35xx/asset_xflash.c#L326)
2. **The audio task primes and fills the ring.** It invokes the player-provided source callback to decode or copy audio into stereo PCM buffers in DMEM, an internal data memory region. Mono produces the same sample on both channels. Each hardware transfer contains 256 stereo sample frames on the default build, so a transfer can span pack block boundaries or cross the end of a loop. The I2S peripheral fetches PCM with its own DMA and sends a serial audio stream to the DAC. The default SDK interrupt callback marks only a safe completed transaction reusable and wakes the audio task. PCM decoding runs in that task's refill callback. [Audio refill service](../../platform/cc35xx/audio_i2s.c#L179) · [Player's source callback](../../platform/cc35xx/av_player.c#L47) · [I2S wiring and clocking](../audio.md#i2s-and-scheduling)
3. **The console task watches audio progress.** The display scheduler takes the last confirmed DMA sample position and estimates progress since that completion, with interpolation capped at one transaction and the result capped at the total audio length. It uses that estimate to choose video frames. The audio completion watchdog and the final drain wait use confirmed progress. [Position and progress](../../platform/cc35xx/audio_i2s.c#L212) · [A/V loop and drain](../../platform/cc35xx/av_player.c#L100)

Four default 256-frame transfers give **4,096 B** of stereo PCM storage. That is about **23.2 ms at 44.1 kHz** or **46.4 ms at 22.05 kHz** when the ring is full. The service margin at any instant depends on how many transfers remain queued when refilling is delayed. The pack's audio block size follows the video cadence, while the I2S transfer size is fixed by the audio configuration. [Ring sizing](../../platform/cc35xx/audio_i2s.h#L4) · [Queue refill](../../platform/cc35xx/audio_i2s.c#L339)

## How the two schedulers respond to delays

| | With audio | Silent |
| --- | --- | --- |
| Clock | Estimated I2S sample position, relative to the start of the current loop. | Elapsed time from the profiler's cycle counter, compared with cumulative frame deadlines. |
| On time | Waits in 1 ms task delays until the next frame's slot starts, then decodes and sends its changed bands. | Decodes and sends the frame, then sleeps for most of the remaining time and waits out the tail. |
| Falling behind | Plays the next pending frame when the due index is at most one ahead. If the due index is more than one ahead, jumps to that frame and counts the skipped indices in `dropped`. | Sends every frame in order. A frame whose work finishes after its cumulative deadline increments `late`. The silent path reports zero scheduler drops by design. |
| Late definition | Increments `late` if the next slot has already started by the time the frame's output completes. | The completion time has passed the current frame's deadline. |

At 30 fps and 44.1 kHz, frame 12 first becomes due at sample position **17,640**, counting from zero. If the next pending frame is 10 at that point, the player skips 10 and 11 and presents 12. If the next pending frame is 11, it still presents 11. An A/V frame that finishes at or after the start of frame 13's slot, at sample position **19,110**, counts as late for frame 12. [Due and late calculations](../../assets/asset_av.c#L17) · [Silent deadline loop](../../platform/cc35xx/asset_player.c#L465)

The jump has a pixel consequence. Suppose a band changed in frame 11 and is marked SKIP in frame 12. If the board jumped over frame 11, those rows of panel memory could still have frame 9's pixels. On a jump, the A/V player looks backward for the most recent RAW or LZ4 block for each band and sends the recovered picture. During an ordinary sequential play, SKIP leaves the panel's existing rows in place. This check works because every changed band is independently decodable. [Band recovery](../../assets/asset_av.c#L42) · [A/V band loop](../../platform/cc35xx/av_player.c#L132)

## What happens at a loop, a stop, or a fault

- **Loop wrap** keeps one I2S session running for all repetitions. The audio source wraps its read position at the clip boundary and can fill a transfer in two pieces when it straddles that boundary. The next video loop's frame zero becomes due when audio reaches that loop's base sample. At the normal end of the last loop, the player waits for the final audio completion before teardown. [A/V wrap and tail](../../platform/cc35xx/av_player.c#L47) · [Loop-wrap test and board evidence](../benchmark-experiments.md#av2-av-loop-gaps-and-the-music-scene)
- **Panel Stop** uses `POST /asset/stop` on builds that expose it. The HTTP handler sets a flag and the player checks it between frames or while waiting for its audio tail. The A/V source ramps its next refill to zero, then fills silence. The player allows already queued audio and the ramp to play before asking I2S to stop. The silent loop exits at its frame boundary. In either case, the video command releases its LCD buffers, and the panel resumes LVGL. [Stop handler](../../platform/cc35xx/asset_service.c#L44) · [Audio fade and teardown](../../platform/cc35xx/av_player.c#L76) · [Demo panel](demo-panel.md)
- **An audio fault** can trigger bounded drain and recovery. Recovery primes from confirmed completion so the audio source can regenerate pending samples. Three failed recovery attempts without a new completion latch a failure and later starts refuse until device reset. The A/V loop also has a completion watchdog so a stuck audio position cannot block the console indefinitely. [Driver fault handling](../../platform/cc35xx/audio_i2s.c#L339) · [A/V completion watchdog](../../assets/asset_av.c#L3) · [I2S chip-limit history](../chip-limits.md#7-i2s-can-remain-wedged-after-wi-fi-join-no-documented-peripheral-reset)

## What verify and install can do to playback

On the full product's default media profile, the `audio` task runs at FreeRTOS priority 9 and the media/console task at 8. The HTTP client task handling an OTA verify runs at priority 1. The media tasks can preempt the HTTP work when they are runnable. In the 2026-11-28 AV2 board check, the 44.1 kHz stereo clip ran **900 frames over six loops** during a concurrent verify capped at 250 KB/s. It logged **zero late frames, scheduler drops, and underruns**, with a longest frame gap of about **35.0 ms**. This is one measured clip and update configuration. [Priority definitions](../../platform/cc35xx/bringup.h#L5) · [HTTP task](../../platform/cc35xx/web.c) · [AV2 board check](../benchmark-experiments.md#av2-av-loop-gaps-and-the-music-scene)

Install adds slot preparation. On the default `CC35_ERASE_AUDIO=0` installing build, firmware drains and pauses I2S around the slot erase and reprimes it afterwards. The video can spend the erase holding the last picture because its scheduling clock is paused. The frame's lateness is judged against that same sample clock, and the pause is intentional, so a long still picture can coexist with zero late frames and zero underruns. In the recorded 16 MB product install on firmware 0.5.0.4, the RTC-based frame gap was **17.147 s** and the erase bracket was **17.097 s**. In the comparison runs on 0.5.0.3, preparing the slot before playback moved that hold outside the play. [Install audio hooks](../../platform/cc35xx/ota/ota_verify.c#L79) · [Install benchmark and GAP1 retest](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04) · [Firmware update lifecycle](wifi-ota-and-flash.md)

The scheduling counter `dropped` measures how many frame indices the A/V player skipped. The demo panel's live **Dropped** metric follows `over50`, which counts gaps over 50 ms. Audio offset is the sample-clock estimate at video completion relative to its slot start. Interpreting a held picture takes the RTC gap and, for an install, the erase timing. [Telemetry and benchmarks](telemetry-and-benchmarks.md)
