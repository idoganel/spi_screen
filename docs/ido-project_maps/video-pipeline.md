# From a video file to pixels on the ST7789

[Project map](README.md) · [Audio and frame pacing](audio-and-frame-pacing.md) · [LVGL and display](lvgl-and-display.md)

`ASSET PLAY` reads a prepared clip from an asset pack, decodes one horizontal band at a time, and sends the changed bands straight to the display. The CPU reads the pack and prepares pixels. The display's direct memory access (DMA) engine moves those pixels from internal RAM to SPI1, and the ST7789 retains them in its own graphics RAM (GRAM). [Video player](../../platform/cc35xx/asset_player.c#L397) · [Band loop](../../assets/asset_playback.c#L28)

## Prepare the clip on the PC

1. **Choose what goes into the square.** `tools/assetpack.py` runs FFmpeg on a local input. It selects a time range and frame rate, scales the source to cover 240×240, and crops it. Optional horizontal crop, denoise, and channel quantization change what the encoder sees. Reducing noise or color variation can make a pack smaller, with a visible quality trade-off. [FFmpeg front end](../../tools/assetpack.py#L26) · [Encoding experiments](../benchmark-experiments.md#vp1-video-pipeline)
2. **Convert and pack.** The host `assetpack` executable converts the frames to RGB565, a 16-bit format with 5 red, 6 green and 5 blue bits. It writes each video pixel high byte first, in the order the display expects on the wire. It compares each band with the preceding frame and tries compression on changed bands. When the source has audio, the converter can add a matching audio track as a separate entry. [Band encoder](../../tools/assetpack/asset_encode.c) · [Audio conversion](audio-and-frame-pacing.md#how-the-pack-stores-audio)
3. **Give the clip an ID.** The result is an `SPASSET1` pack whose manifest names entries and records their types, dimensions, lengths and frame rates. One pack can carry several named clips, images and animations. A video entry supports up to 30 fps and 18,000 frames at the format level. The selected storage capacity and the shorter audio-entry limit determine what fits or plays on a given build. [Pack format](../assets.md#binary-format-versions-1-and-2) · [Entry checks](../../assets/asset_pack.c#L82)

## Read one band record

Each video frame has **eight full-width bands**. Seven have 34 rows each, or `240 × 34 × 2 = 16,320 B`. The last has the remaining two rows, or 960 B. Every record is 12 bytes and gives the codec, stored size, and offset within the entry. The decoded size follows from the band number. This layout keeps each full band below the SDK's 16,383-byte DMA job limit. [Pack block reader](../../assets/asset_pack.c#L115) · [LCD transport contract](../firmware.md#transport-contract)

| Codec | Encoder writes | Player does |
| --- | --- | --- |
| `SKIP` | A record with zero payload when the converted band matches the same band in the preceding frame. | Leaves those rows of the panel's GRAM alone during sequential playback. |
| `RAW` | The full band in wire order when compression saves no bytes. | Copies the band into a draw buffer. |
| `LZ4` | A compressed, independently decodable band when it is smaller than RAW. | Expands it into the same draw buffer and checks the decoded length. |

Frame zero carries every band so it can establish the whole picture, including after a loop wraps. The encoder compares whole bands, so even a small pixel change can require sending the band's full rectangle. The active format implements SKIP, RAW and LZ4. The proposed XOR-delta experiment is tracked as VP2. [Encoder](../../tools/assetpack/asset_encode.c#L90) · [Decode function](../../assets/asset_pack.c#L208) · [VP2 proposal](../tasks/VP2.md)

## Choose where the pack lives

| Source | What supplies playback bytes | How it gets there |
| --- | --- | --- |
| **RAM** (`ASSET SRC psram`) | The validated pack in PSRAM, the board's external working RAM. The CPU reads it directly. | HTTP `POST /pack` or a UART load. A committed retention header allows the firmware to revalidate and reuse the pack after a soft reset. Power loss requires another source or upload. |
| **Flash** (`ASSET SRC flash`, shown as `src=builtin`) | The CPU reads pack bytes directly from the application image's `.asset_flash` section in mapped main flash. | The build embeds the pack selected by `ASSET_PACK`. Full firmware builds can embed a pack. The 16 MB demo build provides space for the larger demo clip, and the separate OTA Lite build omits asset playback. |
| **Internal asset store** (`src=store`) | A PSRAM copy the firmware loads from a reserved region of main flash at boot when a valid retained RAM pack is absent. | `ASSET SAVE` stages the current RAM pack for a reset and a boot-time write. The reserved store holds up to 1,310,656 pack bytes and survives a power cycle. |
| **External SPI NOR** (`ASSET SRC xflash`) | The `xstream` task reads packed frames from the separate chip on SPI0 and fills a PSRAM ring. The video player consumes those frame records in order. | Firmware with `CC35_XFLASH` and the external chip can load a pack over UART. The player prefills up to eight 128 KiB slots, waits on an empty ring, and supports silent playback through this route. A clip with an audio partner requires `noaudio` here. |

The demo panel's source selector exposes RAM and the built-in image pack. The external stream changes how the CPU receives the band data. Both the stream and the mapped sources feed the same display path through the internal band buffers. [Demo panel controls](demo-panel.md) · [Asset source and commands](../../platform/cc35xx/asset_player.c#L804) · [Internal store boot copy](../../platform/cc35xx/asset_flash_store.c#L107) · [External flash producer](../../platform/cc35xx/asset_xflash.c#L305) · [Build layout and embedding](../../firmware/cc35xx/makefile)

### What the validation covers

On the mapped path, `asset_pack_open` checks the header, whole-pack and per-entry CRC32 values, and the structure of the manifest and block tables. It checks canonical offsets, payload lengths and allowed codecs before exposing entries. LZ4 block contents are expanded during playback, and the decoder verifies that each produces the expected number of bytes. CRC32 provides an integrity check for stored or transferred media. Firmware-update authentication follows [a separate verification path](wifi-ota-and-flash.md). [Pack open and decode](../../assets/asset_pack.c#L129)

External flash uses a committed envelope around the pack. Source selection checks the envelope, header and manifest. The upload's finish path and explicit `ASSET VERIFY` scan the stored pack for integrity, and the streamer checks individual frame descriptors as it reads them. The distinction keeps opening a large external pack from requiring a full reread. [External store opening and verification](../../assets/asset_xstore.c#L81) · [Streamed frame checks](../assets.md#store-layout)

## Follow one frame through the board

```mermaid
flowchart LR
    P["Pack in PSRAM or main flash"] --> C["CPU reads band record"]
    X["External flash on SPI0"] --> R["Packed-frame ring in PSRAM"]
    R --> C
    C -->|"RAW or LZ4"| B["Free DTCM band buffer"]
    B --> D["LCD DMA over SPI1"]
    D --> G["ST7789 panel GRAM"]
    C -.->|"SKIP leaves rows as they are"| G
```

1. **Hand over the display.** The asset console handler pauses LVGL, drains its outstanding display work, and lets it release the LCD buffers. The video player claims the shared buffers. On exit it drains its own final transfer and releases the claim. The handler restores the prior LVGL pause state. [LVGL handoff](../../platform/cc35xx/lvport.c#L345) · [Asset player](../../platform/cc35xx/asset_player.c#L397)
2. **Decode into the free buffer.** The default `host8` path uses a pair of 16,320-byte buffers in DTCM, the CPU's fast data memory. The CPU copies RAW bands or decompresses LZ4 bands from the selected source. The full product defaults to the project's M33 LZ4 decoder (`CC35_LZ4_FAST=2`). Compressed-data prefetch is an optional build experiment and defaults to off. [Player buffer selection](../../platform/cc35xx/asset_player.c#L426) · [Build defaults](../../firmware/cc35xx/makefile#L242) · [LCD buffers](../../platform/cc35xx/lcd_buffers.c)
3. **Wait, submit, alternate.** While band N is being sent from one buffer, the CPU can decode band N+1 into the other. It waits for band N to complete before submitting the next band, then switches buffers. The driver can continue its existing panel write window for consecutive bands. A gap in the written rows, such as after a SKIP, calls for a new window when the next changed band arrives. [Band loop](../../assets/asset_playback.c#L28) · [Window continuation rules](../../platform/cc35xx/st7789_math.c#L9)
4. **Send wire-order bytes unchanged.** The chip's host DMA cannot read PSRAM or flash, and 16-bit SPI DMA from DTCM corrupts alternate words. The player feeds wire-order bytes from DTCM in 8-bit SPI frames, so two successive bytes form each RGB565 pixel on the wire. The `host16dmem` video experiment uses a byte swap and a separate memory path, with a known first-frame freeze on board #2X. The `hdr32` setting probes the hardware and plays using the `host8` path. [DMA planning](../../platform/cc35xx/st7789_math.c#L52) · [DTCM limit](../chip-limits.md#1-8-bit-spi-dma-from-dtcm-works-16-bit-does-not) · [Transport experiments](../benchmark-experiments.md#vp1b-product-default-and-held-frames)

## Work through the frame budget

At 30 fps, a frame has about **33.3 ms**. A completely changed frame needs `240 × 240 × 2 = 115,200 B` on SPI1. At 40 MHz the ideal payload time is **23.04 ms**, before command and transfer overhead. Seven large bands each take roughly 3.26 ms of ideal wire time, and the last takes about 0.19 ms. LZ4 reduces bytes in the pack. SKIP reduces bytes sent to the panel. Alternating buffers overlaps decode with the wire transfer, so a measured wait in the player represents the time still outstanding when it waits. [LCD benchmarks](../benchmarks.md) · [Video benchmark method](../benchmark-experiments.md#vp1-video-pipeline)

For example, if band 0 changes, band 1 is unchanged, and bands 2–7 change, the player sends rows 0–33, skips rows 34–67, and opens another write window at row 68. The next five bands can continue from that window. Skipping one 34-row band removes 16,320 B from the 115,200 B full-frame payload, leaving 98,880 B and about 19.8 ms of ideal wire time. A compressed band still expands to its full decoded rectangle before it crosses SPI1. [Band coordinates](../../platform/cc35xx/asset_player.c#L277) · [Window planning](../../platform/cc35xx/st7789_math.c#L9)

On board #2X on 2026-11-28, the benchmark build with the custom decoder ran the real four-bit-preprocessed clip at **30.000 fps with zero late frames** in a 450-frame run without OTA. The LZ4 average for that test was **8.117 ms**, compared with **21.047 ms** for stock LZ4 in the comparison. The result is tied to that pack and build. An older SPI0-streaming test of a different detailed clip reached 24.612 fps at a 30 fps target despite zero empty-ring events. The decoder took 36.9 ms per frame on average in that test, showing how content and decode cost can determine the limit while the flash producer keeps up. [Custom decoder board check](../benchmark-experiments.md#vp1b-board-check-board-2x-2026-11-28-merge-71903af) · [External flash board results](../x2-board-results.md#step-4-streaming)
