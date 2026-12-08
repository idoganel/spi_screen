# Memory layout, buffers, and data paths

[Project map](README.md) · [LVGL and the display](lvgl-and-display.md) · [Video pipeline](video-pipeline.md) · [Wi-Fi, OTA, and flash](wifi-ota-and-flash.md)

The board stores complete asset packs in PSRAM or flash. The CPU reads those source bytes and prepares small buffers in internal RAM for the peripherals. For the display, the complete picture lives in the ST7789's graphics RAM (GRAM). This arrangement lets a 240 × 240 RGB565 picture occupy 115,200 B on the panel while the firmware works with two 16,320 B draw buffers at a time. [Linker layout](../../firmware/cc35xx/cc35xx_freertos.cmd) · [LCD buffer definitions](../../platform/cc35xx/lcd_buffers.c)

## Where the bytes live

These are the CPU addresses in the full product linker map. Main flash also has physical offsets used by the bootloader and updater. The optional SPI0 chip and the ST7789 each have their own address space on their respective bus.

| Region | Base or location | Capacity and role |
| --- | --- | --- |
| CRAM | `0x00000000` | 32 KiB of internal code RAM. Holds RAM interrupt vectors and code linked to run from RAM, including SDK routines needed during flash operations. |
| DTCM | `0x20000000` | About 64 KiB of fast internal data memory, running at 160 MHz. Holds the default display buffer pair and other data. Feed those buffers to SPI DMA with 8-bit frames. |
| DMEM | `0x28000000` | 512 KiB of internal data RAM, running at 80 MHz. The full product's general `DRAM` linker section starts at `0x28000db0` after shared boot areas. Holds the alternate LCD pair, LVGL pool and stack, network state, audio ring, and OTA workspace. |
| Stacked PSRAM | `0x60000000` | 8 MiB of working RAM. Holds packed media, a heap on Wi-Fi builds, metrics and optional trace records, and an optional SPI0 streaming ring. CPU access supplies the display and audio preparation paths. |
| Main flash | Mapped app window at `0x14000000` | 4 MiB on the original IS25WJ032F board or 16 MiB on the W25Q12PW build. Holds boot images, the application and its built-in pack, and a dedicated asset store. The 16 MiB layout has two application slots. |
| External SPI0 NOR | Its own flash offsets | Optional second chip for asset packs. The board reads it with a separate SPI peripheral, then stages packed frames in PSRAM for playback. |
| ST7789 GRAM | Panel column and row addresses over SPI1 | The controller holds the visible picture. The board sends an address window and pixels for each region it updates. |

[Linker regions and sections](../../firmware/cc35xx/cc35xx_freertos.cmd) · [Memory speeds and DMA limits](../PLAN.md#pixel-transport-the-question-this-poc-answers) · [External flash and panel wiring](../pinout.md)

## Buffers and their owners

| Buffer | Placement and size | Who produces and consumes it |
| --- | --- | --- |
| LCD draw pair | Two 16,320 B bands in `.dtcm_dma`, with another two in `.internalRAM.bss.bands` in DMEM. Each pair takes 32,640 B. | LVGL or direct video owns the pairs at a given time. The CPU renders or decodes one band while SPI1 DMA can read the other. Both pairs are reserved even when a mode uses just one. |
| LVGL object pool and task stack | 64 KiB pool plus 12 KiB stack in DMEM. | LVGL uses its pool for allocations. The `lvgl` FreeRTOS task uses the stack. Both are separate from the pixel band buffers. |
| Default PCM ring | Four transfers × 256 stereo sample frames × 4 B = 4,096 B in DMEM. | The audio task copies or decodes PCM into its next free transfer. The I2S peripheral reads queued transfers through its own DMA. A completely full ring covers about 23.2 ms at 44.1 kHz. |
| Optional SPI0 stream ring | Eight 128 KiB slots in PSRAM, 1 MiB total under `CC35_XFLASH=1`. | The producer puts packed frame records into slots. The video player consumes them and decodes the bands into the LCD pair. |
| HTTP and OTA work buffers | 1,460 B receive buffer plus a reusable 4,096 B SIV chunk buffer and HSM work areas in DMEM. | lwIP returns received bytes to the HTTP worker. Firmware assembles and authenticates each chunk before discarding it on Verify or forwarding it to the installer. |
| Benchmark storage | Gap histogram in PSRAM, plus 512 KiB for 65,536 trace records when `CC35_BENCH_TRACE=1`. | The firmware writes measurements. A trace dump sends the records over the console for the PC report. |

The RGB565 band size is `240 × 34 × 2 = 16,320 B`, under the SDK's 16,383 B DMA job limit. A full-width frame divides into seven of these bands and a last two-row, 960 B band. The default wire-order DTCM path works with 8-bit SPI frames. The native-order DMEM mode can use 16-bit frames. The chip corrupts alternate words when 16-bit SPI DMA reads DTCM. [Display transport contract](../firmware.md#transport-contract) · [DMA placement rules](../../platform/cc35xx/st7789_math.c#L33-L58) · [DTCM hardware result](../chip-limits.md#1-8-bit-spi-dma-from-dtcm-works-16-bit-does-not)

LVGL and direct video share these display buffers. Pausing LVGL drains its active transfer before it releases ownership. The player claims the same pool, waits for DMA before reusing an in-flight buffer, then releases the pool when playback ends. LVGL resumes and repaints the screen. [Buffer ownership](../../platform/cc35xx/lcd_buffers.c) · [LVGL pause and resume](../../platform/cc35xx/lvport.c#L345-L395) · [Video band loop](../../assets/asset_playback.c)

[LVGL pool and placement](../../config/lv_conf.h) · [LVGL stack](../../platform/cc35xx/lvport.c) · [PCM buffers](../../platform/cc35xx/audio_i2s.c) · [HTTP receiver](../../platform/cc35xx/web.c) · [OTA stream storage](../../common/ota/siv_ota.h) · [HSM workspace](../../firmware/siv_demo/siv_hsm.c) · [Trace storage](../../platform/cc35xx/sys_stats.c)

## Trace an input to its destination

| Source or operation | Buffer and transfer path | Where the bytes end up |
| --- | --- | --- |
| Fan UI or LVGL scene | UI state drives CPU rendering into the selected DTCM or DMEM band pair. The default uses wire-order pixels in DTCM. | SPI1 DMA sends the dirty rectangle to panel GRAM. |
| Uploaded **RAM** clip | `POST /pack` copies bytes from the HTTP receive buffer into the PSRAM asset region. The CPU decodes a band from the validated pack into DTCM during playback. UART upload can also populate the PSRAM region. | The pack stays in PSRAM. SPI1 DMA sends decoded pixels from internal RAM to panel GRAM. |
| Built-in **Flash** clip | The CPU reads packed bytes straight from the application's `.asset_flash` section and decodes each changed band into DTCM. | The pack stays inside the running image. The LCD DMA still reads DTCM for the default transfer. |
| Saved internal asset store | A boot-time save copies the retained pack into a reserved main-flash region. On a later boot, the store can be loaded into PSRAM when a valid retained PSRAM pack is unavailable. | Main flash keeps the saved copy across power loss. Playback reads the PSRAM copy. |
| Optional SPI0 clip | SPI0 DMA reads into a 4 KiB DMEM intermediate buffer. The CPU copies those bytes into the PSRAM frame-slot ring. The player decodes bands into DTCM. | SPI1 DMA sends pixels to GRAM. The packed clip remains on the external chip. This streaming path plays video without audio. |
| Audio track | The CPU reads the paired audio entry from the selected mapped pack and copies PCM or decodes ADPCM into the DMEM ring. | I2S DMA reads the ring and sends audio samples to the DAC. |
| Firmware verify or install | Wi-Fi data goes through the HTTP receive buffer and is assembled into bounded chunks in the DMEM OTA workspace. The HSM authenticates each chunk. | Verify reuses the workspace after checking each chunk. Install passes authenticated data to the flash update writer for the inactive app slot. |

Notice where the data changes form. A video source holds packed bands. The LCD pair holds RGB565 pixels in transfer order. The audio ring holds playable PCM. Each peripheral reads its own prepared buffer. [Video sources](video-pipeline.md#choose-where-the-pack-lives) · [SPI0 intermediate buffer](../../platform/cc35xx/xflash.c) · [Audio path](audio-and-frame-pacing.md#what-happens-after-play) · [Firmware update path](wifi-ota-and-flash.md#what-a-wi-fi-verify-does)

## How PSRAM is divided

The boot chain uses the first 4 KiB, starting at `0x60000000`. The 64 B retention header begins at `0x60001000` and the packed asset bytes follow at `0x60001040`. After the pack come the benchmark region, the optional SPI0 ring, and the FreeRTOS heap when Wi-Fi is linked. The linker reserves those areas separately. A retained header and a validation pass let a pack survive a supported soft reset with PSRAM powered. A saved main-flash pack can survive power loss. [PSRAM layout and capacity](../../assets/asset_runtime.h#L5-L39) · [Linker section order](../../firmware/cc35xx/cc35xx_freertos.cmd#L178-L197) · [Asset restore](../../platform/cc35xx/asset_player.c#L764-L798)

For a full build with Wi-Fi, the pack capacity is 8 MiB minus 4 KiB of boot scratch, 64 B of retention header, 320 KiB of heap, and 1,088 B of gap statistics. Enabling the trace reserves another 512 KiB. With Wi-Fi and trace on, the pack limit is **7,531,392 B** with SPI0 streaming off or **6,482,816 B** with it on. These limits apply to entire packs, including their headers and tables. They come from the current capacity formula. [Build-dependent reserve calculation](../../assets/asset_runtime.h#L16-L39)

## Read the 16 MiB product map

The checked-in `mb16-demo` example uses `CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.3.0.0`. Its link map reports the following allocations. A different clip or build flag can change them. [O1c build results](../memory-map.md#o1c-16-mb-product-install)

| Internal region | Allocated | Linker headroom |
| --- | ---: | ---: |
| CRAM | 14,612 B | 18,156 B |
| DTCM | 55,421 B | 10,114 B |
| DMEM general `DRAM` region | 500,541 B | 20,211 B |

The signed image was 1,773,696 B against a 6,750,228 B signed-file budget. The **physical** 16 MiB flash map puts the 1,310,720 B asset store at offset `0x1b3000`, application slot 1 at `0x31d000`, and application slot 2 at `0x98e000`. Each physical slot is 6,754,304 B. The application's mapped address is a CPU address and the numbered slot starts are flash-chip offsets. The update writer targets the inactive slot, outside the dedicated asset store. [Flash slot map and audit](../siv-ota.md#flash-map)
