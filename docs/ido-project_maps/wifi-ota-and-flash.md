# Wi-Fi, firmware updates, and flash

[Project overview](README.md) · [Demo panel](demo-panel.md) · [Telemetry and benchmarks](telemetry-and-benchmarks.md)

The board uses the same Wi-Fi link to receive playable media and firmware updates. The operation selected by the HTTP route determines what happens to the bytes. An asset upload fills a media buffer, a firmware verify checks a package in RAM, and a firmware install writes an inactive application slot. The two video highlights in the demo panel run the verify path.

## Follow the bytes from the PC

| Operation | Where the bytes go | What success means |
| --- | --- | --- |
| `POST /pack` | The incoming asset pack fills a region of the board's stacked 8 MiB pseudostatic RAM (PSRAM). | The pack is validated and becomes available for playback. It can survive a supported soft reset while PSRAM stays powered. |
| `ASSET SAVE` or `POST /save` | The board stages a save request, resets, and copies the retained PSRAM pack to the main flash asset store early in boot, before Wi-Fi starts. | The pack can be restored after a power cycle. |
| `POST /ota/verify` | A reusable chunk buffer in internal data memory (DMEM) holds the data while the hardware security module (HSM) processes it. | The complete SIV container passed its structural and per-chunk authentication checks. |
| `POST /ota/install` | The same chunk path feeds authenticated bytes to TI's Platform Security Architecture firmware-update API (PSA FWU), which writes the inactive vendor app slot. | The image is staged for a requested reboot. Boot and acceptance are later steps. |

The PSRAM upload marks its retention header as in progress, validates the received pack, then commits the header. Boot revalidates a retained pack before using it. The persistent asset store has one slot and commits its header last. If an interrupted replacement leaves that store unavailable, boot can still select the built-in pack when no valid retained pack is present. The external SPI0 NOR asset store is an additional media source on its own bus. It is physically separate from the main flash that contains the boot and firmware slots. [PSRAM retention](../assets.md#p1-retained-pack-offline-implemented-board-confirmation-pending) · [Flash asset store](../assets.md#p2-flash-persistence) · [External NOR playback](video-pipeline.md)

## The running image determines what can be updated

The same CC35xx project produces several layouts. A **vendor slot** is space on main flash for one signed application image. An install needs a second slot so the running application remains available while the new one is written and tried. The slot's physical size includes metadata and reservations, so its writable signed-image budget is slightly smaller.

| Image and main flash | Wi-Fi update capability | App slot arrangement |
| --- | --- | --- |
| Full product, 4 MiB IS25WJ032F | With `CC35_SIV_OTA=1`, verify only (`ota=verify`). | One app slot, 1,814,528 B physical. |
| Lite Wi-Fi OTA demo, 4 MiB IS25WJ032F | With `CC35_OTA_LITE=1 CC35_SIV_OTA=1`, verify and install. The small status app and resized TI bootloader and wireless-firmware regions make room. | Two 1,556,480 B slots, 1,552,404 signed bytes each. |
| Full product, 16 MiB W25Q12PW | `CC35_FLASH_MB=16` builds with SIV OTA and install (`ota=install`). It can run the full media demo and the update lifecycle. | Two 6,754,304 B slots, 6,750,228 signed bytes each in the documented map. |

Ordinary 4 MiB product builds default to SIV OTA off, and `CC35_DEMO=1` enables SIV OTA by default. The 16 MiB map places the dedicated 1,310,720 B asset store at physical offset `0x1b3000`, outside both app slots. A built-in clip lives inside its app image and consumes part of that image's budget. The earlier standalone SIV UART demo uses a different flash map and can use larger records than the HTTP path. [Build flags](../../firmware/cc35xx/makefile) · [4 MiB product layout](../assets.md#layout-and-capacity) · [Lite layout](../memory-map.md#o1b-lite-ota-on-4-mib) · [16 MiB layout](../siv-ota.md#flash-map) · [Embedded clip](../assets.md#16-mb-built-in-clip)

## What a Wi-Fi verify does

1. The PC sends a SIV2 container. The board's `http` task reads it over TCP using lwIP. The container starts with a 64 B header and carries ordered, separately sealed chunks with up to 4,096 B of plaintext each. The stream checks the request length, record boundaries and final completion. [HTTP worker](../../platform/cc35xx/web.c#L235-L291) · [Stream parser](../../common/ota/siv_ota.c)
2. The HSM supplies the AES operations used to decrypt each record and recompute its authentication tag. The tag binds the plaintext to the container header and to its position in the stream. The receiver can reuse the buffer after each chunk, so the workspace stays bounded as the update gets larger. [Chunk open and validation](../../firmware/siv_demo/core/siv_update.c#L55-L110) · [Memory footprint](../memory-map.md#o1a-wi-fi-verification)
3. A successful verify returns a verdict over HTTP and prints an OTA result on UART. Its scope is SIV structure and authentication under the repository's demo key. TI image-signature enforcement and eligibility to boot are separate stages in the firmware update path. [Verify contract](../siv-ota.md#wi-fi-verification-in-the-product-image) · [Boot and commit](../siv-ota.md#commit-slot-state-and-fuses)

### The receiver sets the pace

By default the board caps OTA request-body reads at **250 decimal KB/s**. A request can pass `?rate=<KB/s>` to override that value, with `0` selecting uncapped reads. In a capped request, the receive loop earns byte credit from the RTC and waits on FreeRTOS ticks before reading again. TCP supplies backpressure when the board slows its consumption. For a 4.75 MB request, a 250 KB/s cap alone implies roughly 19 seconds of transfer time. Authentication, scheduling, and any flash work affect the observed duration. The board's `kb_s` divides authenticated plaintext bytes by elapsed time, so even a healthy run can read below the configured cap. [Rate and receive loop](../../platform/cc35xx/ota/ota_verify.c#L180-L210) · [Token bucket](../../common/ota/siv_ota.c#L120-L148) · [Result fields](../../platform/cc35xx/ota/ota_verify.c#L307-L326)

The `http` worker owns the parsing and HSM path for one request at a time. The `http_accept` task can reply while the worker is occupied. An installing build serves `GET /ota/status` from that busy path and rejects competing operations. Product defaults put audio at FreeRTOS priority 9, video and LVGL at 8, and HTTP at 1. This gives media tasks first use of available CPU during verification. The lite build uses its own tested priorities. The V5 soak recorded 246 successful verifies across OTA-only, video, and mixed workloads at capped and uncapped settings. In that video-plus-tone test (T2), the longest frame gap was 39.1 ms and audio reported zero underruns. [HTTP task creation and busy handling](../../platform/cc35xx/web.c#L366-L435) · [Product priorities](../../platform/cc35xx/bringup.h#L5-L24) · [V5 results](../benchmark-experiments.md#v5-soak-and-adoption-board-2x-2026-11-27)

## What changes when the PC asks to install

Assume slot A is the accepted primary and the board is running it. The installer targets B, the inactive slot. Once B is accepted, a later update targets A.

```mermaid
flowchart LR
    A[Running accepted A] -->|Install prepares and writes B| S[Staged B, still running A]
    S -->|OTA reboot| T[Running trial B]
    T -->|Accept, then OTA reboot| B[Running accepted B]
    T -->|Reject, then OTA reboot| R[Running accepted A]
```

1. **Before changing flash**, the install path checks the declared image length and chunk configuration, the writable slot, and version policy. The Wi-Fi installer on the lite and 16 MiB product images requires a strictly newer version with the same major as the running image. It authenticates chunk 0 and validates its TI manifest before preparing the slot. [Preflight and manifest validation](../../firmware/siv_demo/app/siv_fwu.c#L58-L120) · [Chunk-to-writer handoff](../../firmware/siv_demo/core/siv_update.c#L77-L109)
2. **Prepare and write the inactive slot.** If the slot needs cleaning, `psa_fwu_clean()` erases it. A `READY` slot can go straight to `psa_fwu_start()`. Subsequent chunks are authenticated before being passed to `psa_fwu_write()`. If a later chunk fails or the connection drops, previous authenticated chunks may already be in B. The failure path attempts to cancel and clean B. [Slot preparation and cleanup](../../firmware/siv_demo/app/siv_fwu.c#L123-L232) · [Update finish and abort](../../firmware/siv_demo/core/siv_update.c#L112-L133)
3. **Stage, then boot into trial.** After the complete stream is verified and written, `psa_fwu_finish()` and `psa_fwu_install()` mark B for the next OTA reboot. The install reply reports `staged:true`. `POST /ota/reboot` acknowledges with HTTP 202 before the firmware requests the reset. The new app reports its running slot and trial state via `GET /ota/status`. [Staging code](../../firmware/siv_demo/app/siv_fwu.c#L180-L197) · [Status and reboot routes](../../platform/cc35xx/web.c#L95-L152)
4. **Resolve the trial.** Accept requires a running non-primary trial, a healthy previous primary, matching major versions, and no pending reboot. Reject requires a running non-primary trial and no pending reboot. Accept and reject each schedule a change that takes effect on the subsequent OTA reboot. The tested board images use rollback protection disabled in SysConfig and major version 0. That build and boot policy is separate from the checks inside the Accept handler. [Trial guards and commands](../../firmware/siv_demo/app/siv_fwu.c#L244-L355) · [SysConfig choices](../../firmware/cc35xx/spi_screen.syscfg#L112-L115) · [Major version boot result](../software-limitations.md#20-bl2-refuses-vendor-images-with-major-version--0-rollback-off-fuses-0)

## Why erasing a slot affects playback

An early design assumed main-flash operations had to run with the radio stopped. The FR1 board experiment ran about 4,800 erase, program, and verify cycles with Wi-Fi up and found zero data errors or disconnects. It did measure interrupt masking throughout each sector erase. The original IS25WJ032F tests measured individual sector stalls as high as 46 ms with LVGL paused. Those timings are specific to that flash and setup. The asset store still uses its boot-time save sequence. [FR1 results](../flash-radio.md#board-results-2026-11-20) · [Erase constraint](../chip-limits.md#8-flash-writes-work-with-the-radio-up-each-sector-erase-masks-interrupts-for-26-46-ms)

In the default installing image, the writer pauses I2S audio around slot preparation and resumes it for the data writes. During A/V playback, the audio position drives video presentation. When it stops advancing, the panel holds the last frame. Erase duration depends on the size, state, and chip of the destination slot. The incoming file size mostly affects the transfer and write phase. [Audio pause hooks](../../platform/cc35xx/ota/ota_verify.c#L79-L104) · [Audio and frame pacing](audio-and-frame-pacing.md)

| Board #2X, 16 MiB W25Q12PW, `0.5.0.3`, 4.75 MB install capped at 250 KB/s | Slot erased during playback | Slot prepared before playback |
| --- | ---: | ---: |
| Still picture during A/V play | 17.0–17.1 s | 0 s |
| Install duration during the play | 40.1–42.1 s | 24.8–33.5 s |
| FPS during data writes | 29.95–29.97 | 29.98–29.99 |
| Board late / skipped / audio underrun counts in these runs | 0 / 0 / 0 | 0 / 0 / 0 |

Each column summarizes three runs of `v_real` with audio from PSRAM. Preparing the slot still took about 17 s of erase work. The experiment shifted that work before playback, and the demo highlights continue to run verify. GAP1 subsequently measured a 17.147 s frame gap in a repeat on `0.5.0.4`, even though deadline and underrun counters remained quiet during the paused clock. These runs establish the behavior for PSRAM-sourced A/V. The experiment did not exercise a clip being read from the built-in app flash during the install. [Install experiment](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04) · [GAP1 measurement](../tasks/GAP1.md) · [How to read the counters](telemetry-and-benchmarks.md)
