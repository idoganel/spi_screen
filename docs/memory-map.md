# Memory map

## DEMO1 LVGL demos (`CC35_DEMO=1`)

The generated section below compares the default product (`default`) with the demo
preset (`demo-preset` = `CC35_SIV_OTA=1 CC35_LVGL_DEMOS=1`), both unsigned links with zero
project warnings. The demos add 14,272 B of main FLASH over the SIV image and 64 B of DTCM;
DMEM, CRAM and PSRAM reservations are unchanged versus SIV (the 64 KiB LVGL pool is already
reserved and the demos peak at 14,236 B of it). Signed demo image 1,762,952 B in the
1,806,336 B slot: 43,384 B spare (the 64 KiB floor is waived for this image only).
Per-part costs and the switches that would give room back are in
[firmware.md](firmware.md#demo1-lvgl-demos-on-the-board-cc35_lvgl_demos).

| Build | Main FLASH | DMEM | DTCM |
|---|---:|---:|---:|
| Default product | 1,733,812 | 479,165 | 53,973 |
| `CC35_SIV_OTA=1` | 1,741,992 | 495,805 | 53,469 |
| Demo preset | 1,756,264 | 495,805 | 53,533 |
| Demo preset, `CC35_XFLASH=0` | 1,738,532 | 484,701 | 52,097 |
| Demo preset, `CC35_BENCH_TRACE=0` | 1,755,432 | 495,805 | 53,521 |

## O1c 16 MB product install

`CC35_FLASH_MB=16` builds the full product for the W25Q12PW with a Toolbox OTA map and the lite image's install
path (`docs/siv-ota.md`, "16 MB product install"). The generated tables below compare the default product, the 4 MB
demo preset (`demo-preset`) and the 16 MB demo preset (`mb16-demo`: `CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.3.0.0`).
All three builds link with zero project warnings and pass their audit; the 4 MB rows are the HEAD (920c164) numbers, measured with a reference build in a separate directory.

| Build | Signed image | Slot budget | Headroom | FLASH used | DMEM used / free | DTCM used / free | CRAM |
|---|---:|---:|---:|---:|---:|---:|---:|
| Default product (4 MB) | 1,740,576 | 1,806,336 | 65,760 | 1,733,876 | 479,165 / 41,587 | 53,973 / 11,562 | 14,504 |
| 4 MB demo preset | 1,764,036 | 1,806,336 | 42,300 | 1,757,348 | 495,805 / 24,947 | 53,577 / 11,958 | 14,504 |
| 16 MB demo preset (install) | 1,773,696 | 6,750,228 | 4,976,532 | 1,767,008 | 500,541 / 20,211 | 55,421 / 10,114 | 14,612 |

The install path costs 4,736 B of DMEM (`.ota_ram` is 17,792 B; the acceptor's stack grows by 1 KiB), 1,844 B of DTCM
and 9,660 B of signed image over the 4 MB demo preset. DMEM keeps 20,211 B free, above the audit's 16,384 B floor.
A DMEM stack for the HTTP worker (12 KiB here) doesn't fit under that floor: the worker's stack stays in the PSRAM
heap (3,072 words, up from 2,048 for the install chain), and the SDK switches to its own DMEM stack around the sector erase (`FlashWFF3.c:79` to `135`).

Flash map (`tools/mb16_layout.py`, audited against SysConfig and the Toolbox):

| Region | Start | Bytes |
|---|---:|---:|
| Boot sector | `0x000000` | 8,192 |
| BL2 1 / 2 | `0x002000` / `0x068000` | 417,792 each |
| WSOC 1 / 2 | `0x0ce000` / `0x140000` | 466,944 each |
| Storage manifest | `0x1b2000` | 4,096 |
| Vendor-specific (asset store) | `0x1b3000` | 1,310,720 |
| NVOCMP NVS | `0x2f3000` | 131,072 |
| Key storage | `0x313000` | 40,960 |
| Vendor image 1 | `0x31d000` | 6,754,304 |
| Vendor image 2 | `0x98e000` | 6,754,304 |
| Unallocated final sector | `0xfff000` | 4,096 |

The linker window is `FLASH_INT_VEC` 0x2400 plus `FLASH` 0x66ec00 = 0x671000, the slot. The Toolbox's generated
`FLASH_SIZE` says 0x6a2000 and is ignored (software-limitations #13, #27).

## VP1b product decoder

All four variants linked with zero project warnings and passed the
unsigned PSRAM placement audit. The before values for SIV and Lite B
are from the VP1 measurements below.

| Build | Main FLASH before | Main FLASH after | DMEM | DTCM | PSRAM |
|---|---:|---:|---:|---:|---:|
| Default product | 1,733,812 | 1,733,844 (+32) | 479,165 | 53,957 | 8,388,608 |
| Product SIV | 1,741,956 | 1,741,956 (0) | 495,805 | 53,453 | 8,388,608 |
| Product, bundled baseline (`CC35_LZ4_FAST=0`) | 1,733,812 | 1,733,940 (+128) | 479,165 | 53,957 | 8,388,608 |
| Lite SIV B 0.1.0.0 | 1,325,116 | 1,325,116 (0) | 508,533 | 17,793 | 0 |

The default link uses 656 B for the custom decoder at `-Oz`. The
bundled decoder and constants occupied 750 B before VP1b, and the
linker discards them when the custom decoder is selected. Toggling
`LV_USE_LZ4` in the custom build changed main FLASH by 0 B. DMEM, DTCM,
and PSRAM reservations match their before values.

Estimated signed size for the default product is 1,733,844 + 6,848 =
1,740,692 B. The 1,806,336 B app slot leaves 65,644 B, or 108 B above the
65,536 B floor. The generated subsystem report uses the unsigned default map.

## VP1 video experiments

`host16dmem` reuses both 16,320-byte DMEM display bands during the
existing exclusive LCD handoff. The DTCM bands remain available for
LVGL and diagnostics. CPU prefetch reserves 16,320 B of DMEM and NS
uDMA prefetch reserves 16,384 B in two slots. With SDK SPI enabled,
both reserve 8,192 B to leave room for its extra 16 KiB RX band.
`MEM BENCH` borrows an aligned 16,320-byte region past the end of the
mapped pack for the duration of the command, so it requires no new
PSRAM reservation and leaves the pack capacity unchanged.

The default product's main FLASH region uses 1,733,812 B. Using the
D9c signing overhead of 6,848 B gives an estimated 1,740,660 B signed
image and 65,676 B of slot headroom, 140 B above the 64 KiB floor.
The generated subsystem snapshot uses the unsigned default map.

Unsigned linker footprints in bytes, with deltas in parentheses.
Default product, product SIV and Lite B compare with their respective
pre-VP1 footprints. The experimental rows compare with the product SIV
host8 baseline in this table. All linked with zero project warnings and
passed the unsigned PSRAM placement audit.

| Build | Main FLASH | DMEM | DTCM | PSRAM |
|---|---:|---:|---:|---:|
| Default product | 1,733,812 (+64) | 479,165 (0) | 53,957 (0) | 8,388,608 (0) |
| Product SIV, host8 | 1,741,956 (+64) | 495,805 (0) | 53,453 (0) | 8,388,608 (0) |
| `CC35_VIDEO_PROFILE=1` | 1,744,452 (+2,496) | 495,805 (0) | 53,541 (+88) | 8,388,608 (0) |
| `CC35_LZ4_FAST=1` | 1,742,208 (+252) | 495,805 (0) | 53,453 (0) | 8,388,608 (0) |
| `CC35_LZ4_FAST=2` | 1,743,328 (+1,372) | 495,805 (0) | 53,453 (0) | 8,388,608 (0) |
| `CC35_VIDEO_PREFETCH=cpu` | 1,742,312 (+356) | 512,125 (+16,320) | 53,469 (+16) | 8,388,608 (0) |
| `CC35_VIDEO_PREFETCH=udma` | 1,742,920 (+964) | 512,189 (+16,384) | 53,509 (+56) | 8,388,608 (0) |
| `CC35_VIDEO_XFER=host16dmem` | 1,742,308 (+352) | 495,805 (0) | 53,453 (0) | 8,388,608 (0) |
| `CC35_VIDEO_XFER=hdr32` | 1,743,620 (+1,664) | 495,805 (0) | 53,453 (0) | 8,388,608 (0) |
| V5, profile, custom LZ4, uDMA, host16dmem | 1,746,984 (+5,028) | 512,189 (+16,384) | 53,597 (+144) | 8,388,608 (0) |
| V5, profile, bundled O2, SDK SPI, CPU prefetch, hdr32 | 1,746,180 (+4,224) | 520,381 (+24,576) | 53,557 (+104) | 8,388,608 (0) |
| V5, profile, SDK SPI, uDMA, host16dmem | 1,745,284 (+3,328) | 520,381 (+24,576) | 53,597 (+144) | 8,388,608 (0) |
| Lite SIV B 0.1.0.0 | 1,325,116 (0) | 508,533 (0) | 17,793 (0) | 0 (0) |

The raw linker maps are under `build/vp1-*.map`. The two SDK SPI
combinations have 371 B of unallocated static DMEM.

## D9c optional benchmark timeline

The ordered `PSRAM` group places boot scratch, the retained header and pack,
`.bench_psram`, the optional X2 ring, and the optional Wi-Fi heap in that order.
The ring and heap keep their D9b addresses with the same build options.
The unsigned placement audit checks alignment, bounds, overlap, boot copy
records, and the `.asset_psram` input array size compiled from
`ASSET_PSRAM_CAPACITY`.

The 1,072-byte per-play histogram stays in PSRAM to preserve D9b's internal
RAM budget of a few hundred extra bytes. Its reservation rounds to 1,088 B
for 32-byte alignment, compared with 2,048 B in D9b. Trace-enabled builds add
524,288 B for the timeline.
Without the timeline the default pack is 1,088 B smaller than its pre-D9b
capacity of 7,008,192 B.

Unsigned linker footprints and pack capacities in bytes. All six builds
passed the PSRAM placement audit and linked with zero project warnings.

| Variant | FLASH used | DMEM used | DTCM used | D9b pack | D9c pack |
|---|---:|---:|---:|---:|---:|
| Default product | 1,733,716 | 479,165 | 53,957 | 6,481,856 | 7,007,104 |
| Product SIV | 1,741,860 | 495,805 | 53,453 | 6,481,856 | 6,482,816 |
| Product SIV and media priority | 1,741,860 | 495,805 | 53,453 | 6,481,856 | 6,482,816 |
| Product SIV, trace off | 1,741,032 | 495,805 | 53,441 | 6,481,856 | 7,007,104 |
| Default product, trace on | 1,734,512 | 479,165 | 53,969 | 6,481,856 | 6,482,816 |
| Lite SIV B 0.1.0.0 | 1,325,116 | 508,533 | 17,793 | 0 | 0 |

Compared with D9b the default product uses 764 B less FLASH and 12 B less
DTCM. Its DMEM use stays at 479,165 B. The SIV default and Lite B footprints
match D9b. Disabling trace on the D9c SIV product saves 828 B of FLASH and
12 B of DTCM. Product maps are saved under `build/d9c-*.map`.

The default product uses 1,733,716 B in the main linker FLASH region.
Adding 6,848 B for signing gives an estimated 1,740,564 B image and
65,772 B of slot headroom, 236 B above the 64 KiB floor. The generated
report below uses the unsigned default product map. Signing and board
verification remain pending.

## D9b benchmark firmware

Unsigned TI linker footprints in bytes, compared with the same flags at
the start of D9b. FLASH below is the linker's main FLASH region. Vector
and CRAM footprints are identical before and after.

| Variant | FLASH used (delta) | DMEM used (delta) | DTCM used (delta) | PSRAM used (delta) |
|---|---:|---:|---:|---:|
| Product default | 1,734,480 (+1,852) | 479,165 (−384) | 53,969 (+20) | 8,388,608 (0) |
| Product SIV | 1,741,860 (+1,920) | 495,805 (−384) | 53,453 (+20) | 8,388,608 (0) |
| Product media priority | 1,734,480 (+1,852) | 479,165 (−384) | 53,969 (+20) | 8,388,608 (0) |
| Lite SIV B 0.1.0.0 | 1,325,116 (0) | 508,533 (0) | 17,793 (0) | 0 (0) |

The product moves 526,336 B from the pack reservation into
`.bench_psram`. The existing X2 ring and Wi-Fi heap retain their
addresses. The two players share a DMEM formatting buffer. The
generated D9b snapshot used the unsigned D9b SIV product. Raw maps are under
`build/d9b-before-*.map` and `build/d9b-final-*.map`.
Signed image sizes and signed-slot audits still need the signing build.

## D9 benchmark firmware

Signed size, mapped RAM use and signed slot headroom in bytes. Deltas
compare each variant against the same build flags at the starting commit
`40576b4`.

| Variant | Signed image (delta) | DMEM used (delta) | DTCM used (delta) | Signed slot headroom (delta) |
|---|---:|---:|---:|---:|
| Product default | 1,738,880 (+1,536) | 479,549 (0) | 53,877 (+80) | 67,456 (−1,536) |
| Product SIV | 1,746,196 (+1,476) | 496,189 (+8) | 53,353 (+84) | 60,140 (−1,476) |
| Lite SIV, variant B | 1,331,804 (−28) | 508,533 (−8) | 17,793 (+4) | 220,600 (+28) |

The initialized rate setting uses four bytes of DTCM. Fan and timing
statistics reuse existing task stacks and buffers. Product SIV remains
5,396 B below the 65,536 B headroom floor and the existing audit rejects
it. The default product and lite signed audits pass. Linker maps from
before and after are in `build/bench/baseline/` and `build/bench/d9/`
respectively.

## O1b lite OTA on 4 MiB

Physical ranges from `ti_flash_map_config.c` and Toolbox discovery data.
Sizes include the sector-rounded GPE envelope. The default comparison is
TI's 4 MiB **OTA** configuration, as generated for the SIV demo.

| Region | Default OTA start | Bytes | Lite start | Bytes |
| --- | ---: | ---: | ---: | ---: |
| Boot sector | `0x000000` | 8,192 | `0x000000` | 8,192 |
| BL2 1 | `0x002000` | 417,792 | `0x002000` | 172,032 |
| BL2 2 | `0x068000` | 417,792 | `0x02c000` | 172,032 |
| WSOC 1 | `0x0ce000` | 466,944 | `0x056000` | 270,336 |
| WSOC 2 | `0x140000` | 466,944 | `0x098000` | 270,336 |
| Storage manifest sector | `0x1b2000` | 4,096 | `0x0da000` | 4,096 |
| Vendor-specific storage | `0x1b3000` | 0 | `0x0db000` | 8,192 |
| NVOCMP NVS | `0x1b3000` | 131,072 | `0x0dd000` | 131,072 |
| Key storage | `0x1d3000` | 40,960 | `0x0fd000` | 40,960 |
| Vendor image 1 | `0x1dd000` | 1,118,208 | `0x107000` | 1,556,480 |
| Vendor BL3 1 | `0x2ee000` | 0 | `0x283000` | 0 |
| Vendor image 2 | `0x2ee000` | 1,118,208 | `0x283000` | 1,556,480 |
| Vendor BL3 2 | `0x3ff000` | 0 | `0x3ff000` | 0 |
| Unallocated final sector | `0x3ff000` | 4,096 | `0x3ff000` | 4,096 |

The 160 KiB BL2 payload setting clears the 140,904 B Toolbox image by
22,936 B. The 256 KiB WSOC setting clears the 175,616 B image by 86,528 B.
Both fit the Toolbox metadata ranges (BL2 24–400 KiB, WSOC 256–450 KiB).
OTA mirrors both settings into slot 2. The vendor payload computes to
1,512 KiB (minimum 0). The 128 KiB NVS, 40 KiB key storage and 8 KiB vendor
storage satisfy the nonnegative and 4 MiB bounds, the key storage
4 KiB multiple rule and the total capacity check. The GPE boundaries are
4 KiB aligned. Signed-file capacity is 1,552,404 B per lite slot, up 438,272 B
from 1,114,132 B. PSA places file offset 20 at physical slot offset 4,096.

The Toolbox `flash_disc_param_ext_mem`, `flash_disc_param_otfde` and
`flash_disc_param_xspi` inputs feed the aggregate generated
`toolbox/flash_discovery_configuration.json`. Physical windows 0, 1 and 2
are the primary vendor, boot/storage and alternate vendor ranges. The
logical windows are `0x14000000`, `0xa0000000` and `0xa4000000`.
The two copies of the six container pointers in `boot_sector_image.bin`
are the table's slot bases plus `0xffc`. In BL2, WSOC and vendor order they
are `0x002ffc/0x068ffc`, `0x0ceffc/0x140ffc`, `0x1ddffc/0x2eeffc`
for default OTA and `0x002ffc/0x02cffc`, `0x056ffc/0x098ffc`,
`0x107ffc/0x283ffc` for lite. Toolbox reports an aggregate NVS region
covering the storage manifest, vendor storage, NVOCMP and keys.
It starts at `0x1b2000` and spans `0x2b000` by default. Lite moves it to
`0x0da000` and spans `0x2d000`. The generated C map names each subrange.

`ti_build_linker.cmd.toolbox` still reports `FLASH_SIZE=0x111000` for
both configurations. For lite, the linker uses `vendor_app_slot1_size`
from `mem_cfg_extra.txt` plus 8 KiB of GPE overhead. Its window is
`0x17c000`, matching the C map and boot sector. SysConfig and Toolbox
accepted 160/256 KiB and produced signed bundles.

Lite uses vendor-specific storage for two 4 KiB Wi-Fi profile records,
with flash writes before radio start. It drops the product's 1,280 KiB
asset store and leaves the NVOCMP and key reservations unused. The RTOS
heap is 288 KiB in DMEM and the 124 B reset handoff occupies
`0x2807ff80..0x2807fffb`. The 8 MiB PSRAM device stays configured with
zero linked allocations. See the [board handoff](tasks/O1b-board-handoff.md).

| Build | Signed image | DMEM used / free | DTCM used / free | CRAM used | Signed headroom | After 30 KiB SIV reserve |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A, 0.1.0.0 | 1,198,736 | 464,245 / 56,411 | 17,153 / 48,382 | 2,160 | 353,668 | 322,948 |
| B, 0.2.0.0 | 1,312,844 | 488,333 / 32,323 | 17,697 / 47,838 | 14,024 | 239,560 | 208,840 |

All values are bytes. DMEM numbers describe the ordinary `DRAM` linker
region, with the 124 B profile handoff reported separately. The product
build before and after O1b signed to 1,737,344 B. The 553 compile entries,
11,290 defined ELF symbol entries, generated SysConfig input and all 17
generated outputs matched. The map body from `MEMORY CONFIGURATION`
matched byte for byte.

## O1b2 lite Wi-Fi installation

Variant B uses the same 4 MiB layout and 288 KiB DMEM heap as O1b. The
signed limit is 1,552,404 B. The generated `.ota_ram` section is 16,760 B
and holds the SIV chunk stream, the 8,328 B HSM workspace, the HTTP acceptor
stack and state, the AES driver instances and the HSM mailbox. The
8 KiB HTTP worker stack comes from the DMEM heap. The separate 124 B reset
handoff for Wi-Fi credentials is outside the ordinary `DRAM` region.
The vendor-slot erase ranges leave both Wi-Fi profile sectors intact.

| Variant B image | Signed B | Signed headroom B | DMEM used / free B | DTCM used B | CRAM used B | PSRAM used B |
|---|---:|---:|---:|---:|---:|---:|
| 0.1.0.0 | 1,331,832 | 220,572 | 508,541 / 12,115 | 17,789 | 14,132 | 0 |
| 0.2.0.0 | 1,331,832 | 220,572 | 508,541 / 12,115 | 17,789 | 14,132 | 0 |
| 0.3.0.0 | 1,331,832 | 220,572 | 508,541 / 12,115 | 17,789 | 14,132 | 0 |

Compared with the O1b variant B map, the combination uses 18,988 B more
signed flash, 20,208 B more DMEM and 92 B more DTCM. The default product
link retained all 553 compile entries and 11,290 defined ELF symbols.
Its generated SysConfig input and map from `MEMORY CONFIGURATION` match a
fresh build of the starting commit. The O1a verifier also matches its
starting map, generated input, 560 compile entries and 11,374 defined ELF
symbols. The default signed to 1,737,344 B and passed its audit. The O1a
verifier signed to 1,744,720 B with 61,616 B of headroom, confirming the
3,920 B shortfall against its existing 64 KiB audit floor.

## O1a Wi-Fi verification

The default before and after O1a compiled the same 553 source entries. The
linker maps match from `MEMORY CONFIGURATION` through both global symbol
tables, including all 5,673 named address entries. A signed reference from
the main checkout has the same map. Signing was disabled in this worktree
because the build scripts execute a staged Toolbox copy. The OTA signed-size
estimate applies the reference image's 6,700 B difference between signed
size and linked `FLASH` occupancy to the O1a map.

| Bytes | Default | `CC35_SIV_OTA=1` | Delta |
| --- | ---: | ---: | ---: |
| Linked FLASH used | 1,730,644 | 1,738,020 | +7,376 |
| Linked FLASH free | 74,668 | 67,292 | -7,376 |
| Signed image | 1,737,344 | 1,744,720 estimated | +7,376 estimated |
| Signed slot headroom | 68,992 | 61,616 estimated | -7,376 estimated |
| DMEM used | 479,549 | 496,181 | +16,632 |
| DMEM free | 41,203 | 24,571 | -16,632 |
| DTCM used | 53,797 | 53,269 | -528 |
| DTCM free | 11,738 | 12,266 | +528 |

The `.ota_ram` group starts at `0x28075f08` and contains 8,328 B for the
shared HSM backend, 4,392 B for the verifier, 3,196 B for the acceptor's
stack and state, 192 B for AES instances, and 524 B for the relocated HSM
mailbox. CRAM and reserved PSRAM match the default. Disassembly shows a
360 B acceptor entry frame, a 2,160 B HTTP worker entry allocation, and a
456 B verify entry frame before nested calls. Board stack watermarks are
pending. See the [O1a board handoff](tasks/O1a-board-handoff.md).

The estimated signed image falls 3,920 B short of the 64 KiB headroom floor.
If a fresh signed build confirms this, the opt-in image can reclaim space
from the 62,358 B built-in pack. A smaller fallback plus packs delivered
over Wi-Fi would preserve the floor and leave the normal build intact.

## I2S1 opt-in with Wi-Fi linked

The before/after default builds at `697e8b2` matched from `MEMORY CONFIGURATION`
through the end of the linker map. Their compiled source lists, 11,196 defined
ELF symbol entries, and 17 generated SysConfig files also matched.

| Bytes | Default | `CC35_HSM_I2S_TEST=1` | Delta |
| --- | ---: | ---: | ---: |
| Signed image | 1,730,320 | 1,738,160 | +7,840 |
| Signed slot headroom | 76,016 | 68,176 | −7,840 |
| FLASH used | 1,723,620 | 1,731,460 | +7,840 |
| DMEM used | 479,549 | 484,813 | +5,264 |
| DTCM used | 53,609 | 53,089 | −520 |
| CRAM used | 14,072 | 14,072 | 0 |
| PSRAM reserved | 8,388,608 | 8,388,608 | 0 |

The test owns 4,264 B of DMEM, including its 3,072 B stack and a 720 B report line. The four generated
driver objects add 452 B. The opt-in linker moves the existing 524 B HSM mailbox
state from DTCM to DMEM. With LVGL paused, the HSM borrows 4,096 B from each of
the existing DMEM LCD bands. LCD stress uses the separate fill buffer. The
opt-in firmware has 35,939 B free in DMEM and 12,446 B free in DTCM.

The generated tables below stay the default image. See the
[I2S1 board handoff](tasks/I2S1-board-handoff.md).

## X2

X2 (2026-11-22, external-flash packs and streaming playback; full links of the working
tree, 0 warnings in our files and in generated/SDK code, every audit passed). Against the
X1 default rebuilt from the same tree before any X2 change:

| Build | Signed image | FLASH used | DTCM used (free) | DMEM used (free) | PSRAM pack capacity |
|---|---:|---:|---:|---:|---:|
| X1 default (baseline, `build/x2-before-default.map`) | 1,719,888 | 1,713,188 | 53,609 (11,926) | 475,357 (45,395) | 8,056,768 |
| X2 default (`CC35_XFLASH=1`, `build/x2-default.map`) | 1,730,320 (+10,432) | 1,723,620 (+10,432) | 53,609 (11,926), **+0** | 479,549 (41,203), **+4,192** | **7,008,192** (-1,048,576) |
| X2 `CC35_XFLASH=0` (`build/x2-off.map`) | 1,712,588 | 1,705,888 | 52,173 (13,362) | 468,445 (52,307) | 8,056,768, unchanged |

- **PSRAM:** `.asset_ring` takes the top 1 MiB of the pack region (8 slots x 128 KiB,
  `0x606b0000..0x607b0000` with Wi-Fi, directly under the RTOS heap; `0x60700000..0x60800000`
  with `CC35_WIFI=0`). `.asset_psram` shrinks by the same amount: 7,008,192 B with Wi-Fi,
  7,335,872 B without. The ring is NOINIT and owned by `asset_xflash.obj`; the audit pins
  both bounds. `CC35_XFLASH=0` has no ring and the capacity it had.
- **DTCM +0:** every X2 static is in `.internalRAM.bss.*` (DMEM). The audit rejects any
  `.bss`/`.data` input of the X2 objects.
- **DMEM +4,192 B** (budget 8 KiB): `asset_xflash.obj (.internalRAM.bss.xstream)` 3,952 B
  (the 3,072 B producer stack, its TCB, three semaphores, the stream state, the play and
  record scratch), the 256 B `ASSET DONE` text buffer (`.internalRAM.bss.assets`; it also
  grows the `CC35_XFLASH=0` image by 256 B), 8 B for the XF exclusive flag
  (`.internalRAM.bss.xflash`), less 24 B of padding.
- **Flash +10,432 B:** the four new portable modules, the xflash glue and the longer
  console code. The signed image keeps 76,016 B of headroom (the audit minimum is 65,536 B).
  `CC35_XFLASH=0` is +480 B over X1's `CC35_XFLASH=0` (the shared LIST/PLAY/LOAD refactor and
  the DONE buffer); none of the X2 objects, nor the ring, is linked there.

Maps for the three rows: `python -B tools/memmap.py --map build/x2-before-default.map
--variant x2-before --map build/x2-off.map --variant x2-off --map build/x2-default.map
--variant x2-default`. The generated tables at the end of this file are the X2 default.

X1 (2026-11-22, external SPI0 NOR; measured on full links, 0 warnings in our
files, every audit passed). Signed image size and region use per variant:

| Build | Signed image | FLASH used | DTCM used (free) | DMEM used (free) |
|---|---:|---:|---:|---:|
| `CC35_XFLASH=0` (no xflash/guard sources) | 1,712,108 | 1,705,408 | 52,173 (13,362) | 468,189 (52,563) |
| default (`CC35_XFLASH=1`) | 1,719,888 (+7,780) | 1,713,188 (+7,780) | 53,609 (11,926), **+1,436** | 475,357 (45,395), **+7,168** |
| `CC35_LCD_DMA_SDK=1` | 1,719,564 | 1,712,864 | 57,705 (7,830) | 487,613 (33,139) |
| `CC35_FLASH_RADIO_TEST=1` | 1,725,324 | 1,718,624 | 57,849 (7,686) | 485,093 (35,659) |

(The `LCD_DMA_SDK` and `FLASH_RADIO_TEST` rows are also built with
`CC35_XFLASH=1`; the SDK row carries the 16 KB LCD RX buffer back in DMEM.
Those two rows were measured before review moved the 4 KB bounce buffer from
DTCM to DMEM; expect about 4,096 B less DTCM and 4,096 B more DMEM on them now.)

X1 storage, default vs `CC35_XFLASH=0`: DTCM +1,436 B = page/SFDP/command
buffers, counters, mutexes and the bench task TCB. DMEM +7,168 B = the 4,096 B
bounce buffer plus the 3,072 B bench task stack (both `.internalRAM.bss.xflash`;
the audit rejects any xflash use of the LCD's `.dtcm_dma`). Review moved the
bounce buffer out of DTCM, which had dropped to 7,830 B free; it is 11,926 B
free now. The PSRAM bench reuses the
existing 4,096 B `.psram_boot_scratch` reservation at 0x60000000; P1's
header/pack and the RTOS heap do not move. The generated second SPI instance
is linked in both X1 variants, so its SDK cost is on both sides of the
comparison. Maps: `build/x1-off.map`, `build/x1-default.map`
(`python -B tools/memmap.py --map build/x1-off.map --variant x1-off --map
build/x1-default.map --variant x1-default`).

M1d (2026-11-20, reviewer builds; Codex's sandbox again could not read the
ignored asset inputs, so it could not link). All three builds pass with 0
warnings and every audit. Against the M1c default:

| Build | Signed | DTCM | DMEM (free) |
|---|---:|---:|---:|
| M1c default (baseline) | 1,711,596 | 51,881 | 484,541 (36,211) |
| M1d default, TX-only (final, priority on at open) | 1,712,044 (+448) | 51,905 (+24) | 468,189 (52,563), **-16,352** |
| M1d `CC35_LCD_DMA_SDK=1` | 1,711,692 (+96) | 51,905 (+24) | 484,541 (36,211), 0 |
| M1d TX-only + `CC35_DMA_TRACE=1` | 1,714,508 | not measured | not measured |

The DMEM saving is the removed 16,384 B `st7789_rx` buffer. The default map
has no `st7789_rx` and no `SPI_transfer` reference. Tables below are older
generated snapshots.


M1c (2026-11-20, reviewer builds; Codex's sandbox could not read the
ignored asset inputs, so it could not link). All three builds pass with 0
warnings and every audit. Against M1b HEAD (signed 1,710,476 B, DTCM
51,621 B, DMEM 484,541 B):

| M1c variant | Signed bytes (delta) | DTCM used (delta) | DMEM used (delta) |
|---|---|---|---|
| Default | 1,711,596 (+1,120) | 51,881 (+260) | 484,541 (0) |
| `CC35_DMA_TRACE=1` | 1,714,104 (+3,628) | 55,333 (+3,712; 10,202 free) | 484,541 (0) |
| Trace + `CC35_FLASH_RADIO_TEST=1` | 1,719,388 | 55,389 | 498,373 (FR1 stress buffers) |

The default image's growth is the callback-status counters, the first-timeout
snapshot copy and the `LCD DMA` console commands. The trace build adds three
trace-sized snapshots (first, last, console copy) in DTCM. The generated
tables below remain M1b's; no placement changed.

M1b current validation (2026-11-20): the default firmware now builds, signs and
passes all placement/size audits with zero warnings. Generated tables below
were refreshed with `scripts/memmap.ps1 -Variant m1b-default -Document` from
the final M1b default map. Older blocked-build notes below are historical;
their statements about stale generated tables do not describe this M1b run.
The fresh checkpoint default is saved as `build/m1b-before-default.map` and
`build/m1b-before-default.json`; final default artifacts are
`build/m1b-default.map` and `build/m1b-default-memory.json`.

| Metric (bytes) | Fresh checkpoint default | M1b default | M1b delta |
|---|---:|---:|---:|
| Signed application | 1,707,692 | 1,710,476 | +2,784 |
| Linker FLASH used | 1,700,992 | 1,703,776 | +2,784 |
| DTCM used | 51,141 | 51,621 | +480 |
| DMEM used | 484,541 | 484,541 | 0 |
| CRAM used | 14,072 | 14,072 | 0 |
| PSRAM reserved | 8,388,608 | 8,388,608 | 0 |

No DMA buffer, pool, stack or asset reservation moved to another memory
region. Diagnostic state and its console copy use ordinary DTCM; extra async
fields fit the previous LCD section alignment padding. Runtime stack margins
and performance still need the board test in `docs/m1b-dma-timeout.md`.

The final radio-test build (`CC35_FLASH_RADIO_TEST=1`, CPU bounce enabled)
also passes signing, placement/size audits and zero-warning checks. Its
separate subsystem report was generated with
`scripts/memmap.ps1 -Variant m1b-radio` and saved to
`build/m1b-radio-memmap.txt`; map/JSON are `build/m1b-radio.map` and
`build/m1b-radio-memory.json`. The table below compares that opt-in experiment
with **M1b default**, not with a checkpoint radio-test image.

| Metric (bytes) | M1b default | M1b radio-test | Variant delta |
|---|---:|---:|---:|
| Signed application | 1,710,476 | 1,715,920 | +5,444 |
| Linker FLASH used | 1,703,776 | 1,709,220 | +5,444 |
| DTCM used | 51,621 | 51,757 | +136 |
| DMEM used | 484,541 | 498,373 | +13,832 |
| CRAM used | 14,072 | 14,072 | 0 |
| PSRAM reserved | 8,388,608 | 8,388,608 | 0 |

Radio-test free margins: DTCM 13,778 B, DMEM 22,379 B, CRAM 18,696 B,
signed-slot headroom 90,416 B. The test's dedicated 13,824 B DMEM input stays
in `.internalRAM.bss.flash_stress`; DMA buffers stay internal. No coexistence
or performance verdict is inferred from a successful offline build.

FR1 reviewer builds (2026-11-20, `scripts/build-fw.ps1`, audits pass, 0 warnings):

| FR1 variant (FR1 commit, before M1b) | DMEM free | Signed bytes |
|---|---:|---:|
| Default (test=0, bounce=1) | 36,211 B | 1,707,692 |
| Test (test=1, bounce=1) | 22,379 B | 1,713,136 |
| Test (test=1, bounce=0) | not recorded | 1,713,168 |

After M1b the test image (bounce=1) is 1,715,920 signed bytes.

`tiarmobjdump -h build/fw/flash_stress.obj` reports the test owner's dedicated
DMEM input as **13,824 B** (`.internalRAM.bss.flash_stress`, stock test object).
It includes the 4,096-byte stack, TCB, 4,096-byte sector buffer, core snapshots,
health snapshots and 2,304-byte formatter. The earlier CPU-bounce test object
reported 14,000 B before replacing full audio register snapshots with the
minimal lifetime-counter getter; both settings use the same final storage.
The module has 40 B ordinary `.data` (expected in DTCM), plus test-only lifetime
audio counters (12 B) and UART overruns (4 B): **56 B expected DTCM cost**.
Wi-Fi disconnects add 4 B in `.wifi_ram` (DMEM), beyond the 13,824 B dedicated
input. These are not audited region deltas. Core code has no writable
static storage. None of these objects/counters are in the default image.
Object counts do not establish final DMEM free >=16 KiB, alignment overhead,
signed fit, or stack high-water. The stress placement audit enforces the static
margin when linking works; SYS MEM must establish runtime stack margins.

Host check: 29/29 plus 9/9 firmware-helper tests pass on the reviewer machine.

After resolving the pre-existing embedding blocker, rebuild all three variants,
save each map/log before the next sequential build, compare them with memmap,
and regenerate this document with `scripts/memmap.ps1 -Variant fr1-bounce
-Document`. Classifier now assigns flash_stress inputs to `bench/test-only`.
See [flash-radio.md](flash-radio.md) for the exact matrix and validation limits.

M1 validation (2026-11-18): SYS now exposes these linker reservations alongside
live heap/pool/stack data; see [hardware-profile.md](hardware-profile.md).
The normal SYS object adds 9,224 B dedicated DMEM input, 296 B ordinary bss/data
expected in DTCM, and the RTC extension adds 16 B ordinary bss. Optional timeline
storage adds 16,384 B DMEM plus control state; its drawing accumulator is omitted.
Existing draw bands, LVGL pool, audio ring and retained-pack reservations do not
move. All three M1 firmware configurations compile without warnings but fail at
the existing pack `.incbin` step before linking. These are **object-only counts**,
not final image/region deltas or audited placements. The saved pre-M1 Wi-Fi map
(`build/m1/before-wifi1.map`, parsed by memmap) has DTCM 50,721 B, DRAM 475,301 B,
CRAM 14,072 B and PSRAM 8,388,608 B reserved; signed image was 1,701,832 B.
The saved map above is the M1 reference for that comparison.

Date: 2026-11-28
Commit: `920c164` (working tree)

Generated from the TI linker map by `tools/memmap.py` (ported from doom_cc35,
classifier adapted to this project). Regenerate after a firmware build:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant <name> -Document
```

`python tools/memmap.py --map <a.map> --variant A --map <b.map> --variant B`
compares two builds side by side (e.g. `CC35_WIFI=0` vs `1`); `--json` gives
every parsed input section. Runtime numbers (heap/stack high-water) come from
the board (`MEM`, `LV STATS`, `WIFI STATUS`), not from the map.

P2 reserves the final **32 bytes of DRAM at `0x2807ffe0`** as a separate
`ASSET_HANDOFF` region for the NOINIT save/erase request. Ordinary DRAM is
32 bytes smaller; neither boot copy tables nor normal allocations may touch
the handoff. PSRAM header/pack and Wi-Fi heap addresses remain unchanged.
The flash store is outside the XIP application region: physical
`0x0db000..0x21b000`, 1,310,720 B, of which **1,310,656 B** is pack capacity.
The application slot is `0x245000..0x400000`, with a **1,806,336-byte signed
payload limit** and a required 65,536-byte minimum margin. Both builds embed
the same 62,358-byte short fallback pack; large content is uploaded separately.
No second pack buffer is allocated: boot copies a stored pack into the existing
PSRAM pack buffer only when no valid retained pack was found.

A5b validation note (2026-11-18): the comparison used the **pre-A5b
baseline**. Both clean firmware attempts compile the
changed sources but fail assembling the existing `build/assets-short.bin`
`.incbin` before link/sign/audit, so no final map or signed-image delta is
available. The compiler says "Could not find incbin file" even though the
regular 62,358-byte file exists; this task does not change that separate build
issue. The saved baseline map is `build/a5b-before-wifi1.map` (parsed by
`tools/memmap.py` into `build/a5b-before-memory.json`), signed image 1,698,056 B.

Object inspection with TI `tiarmobjdump -h` confirms these **input-section**
changes. They are not final region totals (linker alignment may add padding):

| DMEM input | Before bytes | A5b bytes | Change |
|---|---:|---:|---:|
| audio_i2s `.internalRAM.bss.audio` | 7,616 | 8,016 | +400 |
| asset_player `.internalRAM.bss.assets` | 91,024 | 91,536 | +512 |
| av_player `.internalRAM.bss.assets` | 0 | 640 | +640 |
| Total named inputs | 98,640 | 100,192 | +1,552 |

The audio input remains below the existing 8,192-byte audit ceiling. After the
embedding issue is resolved, rerun both required clean firmware builds and
`scripts/memmap.ps1 -Variant a5b-wifi1 -Document` (and preserve/report Wi-Fi=0)
before treating placement, slot fit, or the static RAM estimate as audited.
Runtime console stack high-water is still a reviewer board measurement.

A5c validation note (2026-11-18): both Wi-Fi and offline clean builds compile
with zero warnings but fail at the same existing `.incbin` step for the regular
62,358-byte `build/assets-short.bin`, before link/sign/audit. A final rebuild
of the changed audio object through its normal make target also has no
warnings. TI `tiarmobjdump -h` reports `.internalRAM.bss.audio` = **8,072 B**,
against A5b's 8,016 B: **+56 B**, with 120 B below the 8,192 B input-section
audit ceiling. The 4096-byte ring and 3072-byte audio stack do not change.
The new watchdog state is on the console stack; it does not move any DMA or
asset allocation. The A/V static report remains 640 B. Existing generated subsystem tables below remain baseline
tables, not an audited A5c linked map. Final region padding, signed image size
and free-space deltas require a successful link and must not be inferred from
this object-only measurement. See `docs/audio.md` for final script results.

F4 (2026-11-18): both clean firmware builds link, sign and pass the audits
with 0 warnings (reviewer run; Codex's sandbox could not read
`build/assets-short.bin`). Wi-Fi signed image 1,701,832 B. Placement changes
are tiny: +24 B DTCM (stream state and window counters), +128 B DMEM (larger
`ASSET PLAY` report buffer). No draw/DMA buffer, pool, stack or PSRAM changes.

P2 signed-image results (both clean builds, 0 project / 0 SDK warnings,
placement/signing audits passed):

| Variant | Signed image | Signed payload budget | Headroom | Built-in pack |
|---|---:|---:|---:|---:|
| Wi-Fi off | 542,260 | 1,806,336 | 1,264,076 | 62,358 |
| Wi-Fi on (default) | 1,689,736 | 1,806,336 | 116,600 | 62,358 |

Before/after Wi-Fi comparison against the P1 map previously recorded here.
Bytes; DRAM usage excludes the separately reserved handoff row.

| Metric | P1 | P2 | Change |
|---|---:|---:|---:|
| Linker FLASH capacity | 3,116,032 | 1,805,312 | -1,310,720 |
| Linker FLASH used | 1,679,028 | 1,683,036 | +4,008 |
| DTCM used | 50,637 | 50,697 | +60 |
| DRAM used | 465,789 | 465,797 | +8 |
| High DRAM NOINIT request | 0 | 32 | +32 |
| CRAM used | 14,072 | 14,072 | 0 |
| PSRAM reserved | 8,388,608 | 8,388,608 | 0 |

Offline FLASH use falls from 1,934,032 to 535,560 B because the default
embedded pack shrinks from 1,464,598 to 62,358 B. That content reduction is
separate from persistence code cost. Offline DTCM grows by 72 B; ordinary
DRAM use is unchanged, plus the same 32-byte handoff reservation.
Saved comparison artifacts are `build/p2-wifi{0,1}.map` and
`build/p2-wifi{0,1}-memory.json`; firmware logs are `build/p2-offline.log` and
`build/p2-wifi.log`. Runtime heap/stack margins still require the board.

<!-- BEGIN GENERATED MEMORY MAP -->

## Regions

All sizes are bytes; **HIGH** means above 90% used. Names are as printed
by TI (some shared-region names are truncated). Reserved wireless/peripheral
and off-target LOG regions are not application RAM. The 1-byte PSRAM region
in `=0` is a linker placeholder, not usable memory.

| Region | Origin | default size | default used | default free | default % used | demo-preset size | demo-preset used | demo-preset free | demo-preset % used | mb16-demo size | mb16-demo used | mb16-demo free | mb16-demo % used |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| CRAM | 0x00000000 | 32,768 | 14,504 | 18,264 | 44.26% | 32,768 | 14,504 | 18,264 | 44.26% | 32,768 | 14,612 | 18,156 | 44.59% |
| FLASH_INT_VEC | 0x14000000 | 9,216 | 8,468 | 748 | 91.88% **HIGH** | 9,216 | 8,468 | 748 | 91.88% **HIGH** | 9,216 | 8,468 | 748 | 91.88% **HIGH** |
| FLASH | 0x14002400 | 1,805,312 | 1,733,876 | 71,436 | 96.04% **HIGH** | 1,805,312 | 1,757,348 | 47,964 | 97.34% **HIGH** | 6,745,088 | 1,767,008 | 4,978,080 | 26.20% |
| TCM_DRAM_NON_SECURE | 0x20000000 | 65,535 | 53,973 | 11,562 | 82.36% | 65,535 | 53,577 | 11,958 | 81.75% | 65,535 | 55,421 | 10,114 | 84.57% |
| CONNECTIVITY_SHARED_M | 0x28000000 | 256 | 132 | 124 | 51.56% | 256 | 132 | 124 | 51.56% | 256 | 132 | 124 | 51.56% |
| BOOT_REPORT_SHARED_ME | 0x28000100 | 3,248 | 0 | 3,248 | 0.00% | 3,248 | 0 | 3,248 | 0.00% | 3,248 | 0 | 3,248 | 0.00% |
| DRAM | 0x28000db0 | 520,752 | 479,165 | 41,587 | 92.01% **HIGH** | 520,752 | 495,805 | 24,947 | 95.21% **HIGH** | 520,752 | 500,541 | 20,211 | 96.12% **HIGH** |
| ASSET_HANDOFF | 0x2807ffe0 | 32 | 32 | 0 | 100.00% **HIGH** | 32 | 32 | 0 | 100.00% **HIGH** | 32 | 32 | 0 | 100.00% **HIGH** |
| PSRAM | 0x60000000 | 8,388,608 | 8,388,608 | 0 | 100.00% **HIGH** | 8,388,608 | 8,388,608 | 0 | 100.00% **HIGH** | 8,388,608 | 8,388,608 | 0 | 100.00% **HIGH** |
| LOG_DATA | 0x90000000 | 262,144 | 0 | 262,144 | 0.00% | 262,144 | 0 | 262,144 | 0.00% | 262,144 | 0 | 262,144 | 0.00% |
| LOG_PTR | 0x94000008 | 262,144 | 0 | 262,144 | 0.00% | 262,144 | 0 | 262,144 | 0.00% | 262,144 | 0 | 262,144 | 0.00% |

## Contributors

Output rows show reserved section spans; input rows show the eight largest
input sections per region. These are two views of the same storage, not
additive totals. Output spans may contain alignment padding not charged
in MEMORY CONFIGURATION's used count. Mixed outputs list each class's
input bytes. Linker holes/reservations are classified as runtime.

Relocated `.TI.ramfunc` appears at both its flash load and CRAM run address;
COPY logging sections are excluded. All parsed inputs and attributes are
available through `--json`. Our objects are split into LVGL, UI, assets,
display, wifi/app and platform by object name prefix.

### default

#### CRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (run) | `.TI.ramfunc` | 14,228 | LVGL: 12,280; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.ramVecs` | 276 | SDK/driver: 276 |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565_swapped.obj (.TI.ramfunc) in .TI.ramfunc [run] | 3,130 | LVGL |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,808 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_mask.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,606 | LVGL |
| input | drivers_cc35xx.a : FlashWFF3.c.obj (.TI.ramfunc) in .TI.ramfunc [run] | 1,268 | SDK/driver |
| input | lvgl_misc_lv_math.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_stdlib_builtin_lv_string_builtin.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_draw_lv_draw_label.obj (.TI.ramfunc) in .TI.ramfunc [run] | 418 | LVGL |
| input | lvgl_draw_lv_draw_line.obj (.TI.ramfunc) in .TI.ramfunc [run] | 416 | LVGL |

#### FLASH_INT_VEC

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.reserved` | 8,192 | runtime: 8,192 |
| output (load/run) | `.resetVecs` | 276 | RTOS: 276 |
| input | <linker> (padding/reservation) in .reserved [load/run] | 8,192 | runtime |
| input | ti_freertos_config.obj (.resetVecs) in .resetVecs [load/run] | 276 | RTOS |

#### FLASH

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.text` | 1,131,712 | LVGL: 108,242; RTOS: 11,812; SDK/driver: 62,508; SDK/network: 862,946; UI: 6,132; assets: 23,176; bench/test-only: 1,786; display: 10,644; platform: 23,100; runtime: 15,986; wifi/app: 5,380 |
| output (load/run) | `.rodata` | 518,880 | LVGL: 134,124; RTOS: 81; SDK/driver: 5,474; SDK/network: 204,904; UI: 155,759; assets: 5,342; bench/test-only: 274; display: 3,945; platform: 6,520; runtime: 642; wifi/app: 1,815 |
| output (load/run) | `.asset_flash` | 62,368 | assets: 62,358; runtime: 10 |
| output (load) | `.TI.ramfunc` | 14,228 | LVGL: 12,280; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.text.__TI` | 3,732 | runtime: 3,732 |
| output (load/run) | `.cinit` | 2,940 | runtime: 2,940 |
| output (load/run) | `.binit` | 16 | runtime: 16 |
| input | ui_fan_atlas.obj (.rodata.ui_fan_atlas) in .rodata [load/run] | 155,520 | UI |
| input | lvgl_font_lv_font_montserrat_48.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 91,912 | LVGL |
| input | asset_blob.obj (.asset_flash) in .asset_flash [load/run] | 62,358 | assets |
| input | lvgl_font_lv_font_montserrat_20.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 16,986 | LVGL |
| input | mbedtls.a : ssl_tls12_server.obj (.text.mbedtls_ssl_handshake_server_step) in .text [load/run] | 10,770 | SDK/network |
| input | lvgl_font_lv_font_montserrat_14.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 8,832 | LVGL |
| input | mbedtls.a : ssl_tls12_client.obj (.text.mbedtls_ssl_handshake_client_step) in .text [load/run] | 8,722 | SDK/network |
| input | mbedtls.a : sha3.obj (.text.mbedtls_sha3_update) in .text [load/run] | 7,628 | SDK/network |

#### TCM_DRAM_NON_SECURE

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.dtcm_dma` | 32,640 | display: 32,640 |
| output (load/run) | `.bss` | 17,848 | LVGL: 28; RTOS: 1,860; SDK/driver: 9,102; SDK/network: 3,805; assets: 84; display: 1,037; platform: 1,768; runtime: 164 |
| output (load/run) | `.data` | 3,485 | RTOS: 794; SDK/driver: 437; SDK/network: 497; UI: 304; assets: 136; bench/test-only: 32; display: 224; platform: 740; runtime: 321 |
| input | lcd_buffers.obj (.dtcm_dma) in .dtcm_dma [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.bss.gl_PSA_Key) in .bss [load/run] | 3,304 | SDK/driver |
| input | ti_drivers_config.obj (.bss.volatileAllocBuffer) in .bss [load/run] | 2,760 | SDK/driver |
| input | hsmddk_cc35xx_its.a : tfm_internal_trusted_storage.c.obj (.bss.asset_data) in .bss [load/run] | 1,600 | SDK/network |
| input | <linker> (.common:lv_global) in .bss [load/run] | 528 | SDK/driver |
| input | ti_drivers_config.obj (.bss.SPIWFF3DMA_objects) in .bss [load/run] | 528 | SDK/driver |
| input | secure_drivers_cc35xx_mbedtls.a : HSMXXF3.c.obj (.bss.operation) in .bss [load/run] | 524 | SDK/driver |
| input | ti_freertos_config.obj (.bss.vApplicationGetIdleTaskMemory.uxIdleTaskStack) in .bss [load/run] | 512 | RTOS |

#### CONNECTIVITY_SHARED_M

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.connectivity_shared_status_section` | 132 | SDK/network: 132 |
| input | wifi_platform_cc35xx.a : bus_hif.c.obj (.connectivity_shared_status_section) in .connectivity_shared_status_section [load/run] | 132 | SDK/network |

#### DRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.internalRAM.bss` | 280,897 | LVGL: 65,536; SDK/driver: 21,509; SDK/network: 1,848; assets: 96,128; display: 65,568; platform: 27,305; runtime: 7; wifi/app: 2,996 |
| output (load/run) | `.wifi_ram` | 177,221 | SDK/driver: 89,088; SDK/network: 5,643; assets: 40,044; runtime: 10; wifi/app: 42,436 |
| output (load/run) | `.internalRAM` | 16,384 | platform: 16,384 |
| output (load/run) | `.internalRAM.data` | 2,608 | SDK/driver: 14; SDK/network: 2,592; runtime: 2 |
| output (load/run) | `.stack` | 2,048 | runtime: 2,048 |
| input | asset_player.obj (.internalRAM.bss.assets) in .internalRAM.bss [load/run] | 92,176 | assets |
| input | <linker> (.common:ram_heap) in .wifi_ram [load/run] | 80,095 | SDK/driver |
| input | lvgl_stdlib_builtin_lv_mem_core_builtin.obj (.internalRAM.bss.lvgl) in .internalRAM.bss [load/run] | 65,536 | LVGL |
| input | web.obj (.bss.web_response) in .wifi_ram [load/run] | 41,024 | wifi/app |
| input | asset_service.obj (.bss.asset_service_snapshot) in .wifi_ram [load/run] | 40,000 | assets |
| input | lcd_buffers.obj (.internalRAM.bss.bands) in .internalRAM.bss [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.internalRAM.bss) in .internalRAM.bss [load/run] | 18,608 | SDK/driver |
| input | st7789.obj (.internalRAM.bss.lcd) in .internalRAM.bss [load/run] | 16,544 | display |

#### ASSET_HANDOFF

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_save_request` | 32 | assets: 32 |
| input | asset_flash_store.obj (.asset_save_request) in .asset_save_request [load/run] | 32 | assets |

#### PSRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_psram` | 7,007,104 | assets: 7,007,104 |
| output (load/run) | `.asset_ring` | 1,048,576 | assets: 1,048,576 |
| output (load/run) | `.externalRAM.rtos_heap` | 327,680 | RTOS: 327,680 |
| output (load/run) | `.psram_boot_scratch` | 4,096 | runtime: 4,096 |
| output (load/run) | `.bench_psram` | 1,088 | bench/test-only: 1,088 |
| output (load/run) | `.asset_psram_hdr` | 64 | assets: 64 |
| input | asset_player.obj (.asset_psram) in .asset_psram [load/run] | 7,007,104 | assets |
| input | asset_xflash.obj (.asset_ring) in .asset_ring [load/run] | 1,048,576 | assets |
| input | ti_freertos_config.obj (.bss.ucHeap) in .externalRAM.rtos_heap [load/run] | 327,680 | RTOS |
| input | <linker> (padding/reservation) in .psram_boot_scratch [load/run] | 4,096 | runtime |
| input | sys_stats.obj (.bench_psram) in .bench_psram [load/run] | 1,088 | bench/test-only |
| input | asset_player.obj (.asset_psram_hdr) in .asset_psram_hdr [load/run] | 64 | assets |

### demo-preset

#### CRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (run) | `.TI.ramfunc` | 14,228 | LVGL: 12,280; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.ramVecs` | 276 | SDK/driver: 276 |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565_swapped.obj (.TI.ramfunc) in .TI.ramfunc [run] | 3,130 | LVGL |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,808 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_mask.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,606 | LVGL |
| input | drivers_cc35xx.a : FlashWFF3.c.obj (.TI.ramfunc) in .TI.ramfunc [run] | 1,268 | SDK/driver |
| input | lvgl_misc_lv_math.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_stdlib_builtin_lv_string_builtin.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_draw_lv_draw_label.obj (.TI.ramfunc) in .TI.ramfunc [run] | 418 | LVGL |
| input | lvgl_draw_lv_draw_line.obj (.TI.ramfunc) in .TI.ramfunc [run] | 416 | LVGL |

#### FLASH_INT_VEC

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.reserved` | 8,192 | runtime: 8,192 |
| output (load/run) | `.resetVecs` | 276 | RTOS: 276 |
| input | <linker> (padding/reservation) in .reserved [load/run] | 8,192 | runtime |
| input | ti_freertos_config.obj (.resetVecs) in .resetVecs [load/run] | 276 | RTOS |

#### FLASH

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.text` | 1,151,392 | LVGL: 115,710; RTOS: 11,952; SDK/driver: 62,614; SDK/network: 863,086; SIV OTA: 5,638; UI: 11,110; assets: 23,296; bench/test-only: 1,786; display: 10,770; platform: 23,720; runtime: 15,976; wifi/app: 5,734 |
| output (load/run) | `.rodata` | 522,656 | LVGL: 134,260; RTOS: 81; SDK/driver: 5,492; SDK/network: 204,904; SIV OTA: 741; UI: 158,251; assets: 5,360; bench/test-only: 274; display: 4,048; platform: 6,772; runtime: 621; wifi/app: 1,852 |
| output (load/run) | `.asset_flash` | 62,368 | assets: 62,358; runtime: 10 |
| output (load) | `.TI.ramfunc` | 14,228 | LVGL: 12,280; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.text.__TI` | 3,732 | runtime: 3,732 |
| output (load/run) | `.cinit` | 2,956 | runtime: 2,956 |
| output (load/run) | `.binit` | 16 | runtime: 16 |
| input | ui_fan_atlas.obj (.rodata.ui_fan_atlas) in .rodata [load/run] | 155,520 | UI |
| input | lvgl_font_lv_font_montserrat_48.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 91,912 | LVGL |
| input | asset_blob.obj (.asset_flash) in .asset_flash [load/run] | 62,358 | assets |
| input | lvgl_font_lv_font_montserrat_20.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 16,986 | LVGL |
| input | mbedtls.a : ssl_tls12_server.obj (.text.mbedtls_ssl_handshake_server_step) in .text [load/run] | 10,770 | SDK/network |
| input | lvgl_font_lv_font_montserrat_14.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 8,832 | LVGL |
| input | mbedtls.a : ssl_tls12_client.obj (.text.mbedtls_ssl_handshake_client_step) in .text [load/run] | 8,722 | SDK/network |
| input | mbedtls.a : sha3.obj (.text.mbedtls_sha3_update) in .text [load/run] | 7,628 | SDK/network |

#### TCM_DRAM_NON_SECURE

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.dtcm_dma` | 32,640 | display: 32,640 |
| output (load/run) | `.bss` | 17,404 | LVGL: 28; RTOS: 1,860; SDK/driver: 8,578; SDK/network: 3,805; assets: 84; display: 1,037; platform: 1,848; runtime: 164 |
| output (load/run) | `.data` | 3,529 | RTOS: 794; SDK/driver: 437; SDK/network: 497; SIV OTA: 4; UI: 412; assets: 136; bench/test-only: 32; display: 224; platform: 672; runtime: 321 |
| input | lcd_buffers.obj (.dtcm_dma) in .dtcm_dma [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.bss.gl_PSA_Key) in .bss [load/run] | 3,304 | SDK/driver |
| input | ti_drivers_config.obj (.bss.volatileAllocBuffer) in .bss [load/run] | 2,760 | SDK/driver |
| input | hsmddk_cc35xx_its.a : tfm_internal_trusted_storage.c.obj (.bss.asset_data) in .bss [load/run] | 1,600 | SDK/network |
| input | <linker> (.common:lv_global) in .bss [load/run] | 528 | SDK/driver |
| input | ti_drivers_config.obj (.bss.SPIWFF3DMA_objects) in .bss [load/run] | 528 | SDK/driver |
| input | ti_freertos_config.obj (.bss.vApplicationGetIdleTaskMemory.uxIdleTaskStack) in .bss [load/run] | 512 | RTOS |
| input | ti_freertos_config.obj (.bss.vApplicationGetTimerTaskMemory.uxTimerTaskStack) in .bss [load/run] | 512 | RTOS |

#### CONNECTIVITY_SHARED_M

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.connectivity_shared_status_section` | 132 | SDK/network: 132 |
| input | wifi_platform_cc35xx.a : bus_hif.c.obj (.connectivity_shared_status_section) in .connectivity_shared_status_section [load/run] | 132 | SDK/network |

#### DRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.internalRAM.bss` | 280,897 | LVGL: 65,536; SDK/driver: 21,509; SDK/network: 1,848; assets: 96,128; display: 65,568; platform: 27,305; runtime: 7; wifi/app: 2,996 |
| output (load/run) | `.wifi_ram` | 177,221 | SDK/driver: 89,088; SDK/network: 5,643; assets: 40,044; runtime: 10; wifi/app: 42,436 |
| output (load/run) | `.ota_ram` | 16,640 | SDK/driver: 716; SIV OTA: 15,924 |
| output (load/run) | `.internalRAM` | 16,384 | platform: 16,384 |
| output (load/run) | `.internalRAM.data` | 2,608 | SDK/driver: 14; SDK/network: 2,592; runtime: 2 |
| output (load/run) | `.stack` | 2,048 | runtime: 2,048 |
| input | asset_player.obj (.internalRAM.bss.assets) in .internalRAM.bss [load/run] | 92,176 | assets |
| input | <linker> (.common:ram_heap) in .wifi_ram [load/run] | 80,095 | SDK/driver |
| input | lvgl_stdlib_builtin_lv_mem_core_builtin.obj (.internalRAM.bss.lvgl) in .internalRAM.bss [load/run] | 65,536 | LVGL |
| input | web.obj (.bss.web_response) in .wifi_ram [load/run] | 41,024 | wifi/app |
| input | asset_service.obj (.bss.asset_service_snapshot) in .wifi_ram [load/run] | 40,000 | assets |
| input | lcd_buffers.obj (.internalRAM.bss.bands) in .internalRAM.bss [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.internalRAM.bss) in .internalRAM.bss [load/run] | 18,608 | SDK/driver |
| input | st7789.obj (.internalRAM.bss.lcd) in .internalRAM.bss [load/run] | 16,544 | display |

#### ASSET_HANDOFF

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_save_request` | 32 | assets: 32 |
| input | asset_flash_store.obj (.asset_save_request) in .asset_save_request [load/run] | 32 | assets |

#### PSRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_psram` | 6,482,816 | assets: 6,482,816 |
| output (load/run) | `.asset_ring` | 1,048,576 | assets: 1,048,576 |
| output (load/run) | `.bench_psram` | 525,376 | bench/test-only: 525,376 |
| output (load/run) | `.externalRAM.rtos_heap` | 327,680 | RTOS: 327,680 |
| output (load/run) | `.psram_boot_scratch` | 4,096 | runtime: 4,096 |
| output (load/run) | `.asset_psram_hdr` | 64 | assets: 64 |
| input | asset_player.obj (.asset_psram) in .asset_psram [load/run] | 6,482,816 | assets |
| input | asset_xflash.obj (.asset_ring) in .asset_ring [load/run] | 1,048,576 | assets |
| input | sys_stats.obj (.bench_psram) in .bench_psram [load/run] | 525,376 | bench/test-only |
| input | ti_freertos_config.obj (.bss.ucHeap) in .externalRAM.rtos_heap [load/run] | 327,680 | RTOS |
| input | <linker> (padding/reservation) in .psram_boot_scratch [load/run] | 4,096 | runtime |
| input | asset_player.obj (.asset_psram_hdr) in .asset_psram_hdr [load/run] | 64 | assets |

### mb16-demo

#### CRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (run) | `.TI.ramfunc` | 14,336 | LVGL: 12,280; SDK/driver: 1,882; SDK/network: 104; display: 48; runtime: 22 |
| output (load/run) | `.ramVecs` | 276 | SDK/driver: 276 |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565_swapped.obj (.TI.ramfunc) in .TI.ramfunc [run] | 3,130 | LVGL |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,808 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_mask.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,606 | LVGL |
| input | drivers_cc35xx.a : FlashWFF3.c.obj (.TI.ramfunc) in .TI.ramfunc [run] | 1,268 | SDK/driver |
| input | lvgl_misc_lv_math.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_stdlib_builtin_lv_string_builtin.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_draw_lv_draw_label.obj (.TI.ramfunc) in .TI.ramfunc [run] | 418 | LVGL |
| input | lvgl_draw_lv_draw_line.obj (.TI.ramfunc) in .TI.ramfunc [run] | 416 | LVGL |

#### FLASH_INT_VEC

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.reserved` | 8,192 | runtime: 8,192 |
| output (load/run) | `.resetVecs` | 276 | RTOS: 276 |
| input | <linker> (padding/reservation) in .reserved [load/run] | 8,192 | runtime |
| input | ti_freertos_config.obj (.resetVecs) in .resetVecs [load/run] | 276 | RTOS |

#### FLASH

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.text` | 1,159,520 | LVGL: 115,710; RTOS: 11,952; SDK/driver: 62,614; SDK/network: 863,094; SIV OTA: 9,386; UI: 11,110; assets: 23,434; bench/test-only: 1,786; display: 10,770; platform: 27,532; runtime: 15,984; wifi/app: 6,148 |
| output (load/run) | `.rodata` | 524,032 | LVGL: 134,260; RTOS: 81; SDK/driver: 5,492; SDK/network: 204,904; SIV OTA: 1,877; UI: 158,251; assets: 5,421; bench/test-only: 274; display: 4,048; platform: 6,915; runtime: 641; wifi/app: 1,868 |
| output (load/run) | `.asset_flash` | 62,368 | assets: 62,358; runtime: 10 |
| output (load) | `.TI.ramfunc` | 14,336 | LVGL: 12,280; SDK/driver: 1,882; SDK/network: 104; display: 48; runtime: 22 |
| output (load/run) | `.text.__TI` | 3,732 | runtime: 3,732 |
| output (load/run) | `.cinit` | 3,004 | runtime: 3,004 |
| output (load/run) | `.binit` | 16 | runtime: 16 |
| input | ui_fan_atlas.obj (.rodata.ui_fan_atlas) in .rodata [load/run] | 155,520 | UI |
| input | lvgl_font_lv_font_montserrat_48.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 91,912 | LVGL |
| input | asset_blob.obj (.asset_flash) in .asset_flash [load/run] | 62,358 | assets |
| input | lvgl_font_lv_font_montserrat_20.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 16,986 | LVGL |
| input | mbedtls.a : ssl_tls12_server.obj (.text.mbedtls_ssl_handshake_server_step) in .text [load/run] | 10,770 | SDK/network |
| input | lvgl_font_lv_font_montserrat_14.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 8,832 | LVGL |
| input | mbedtls.a : ssl_tls12_client.obj (.text.mbedtls_ssl_handshake_client_step) in .text [load/run] | 8,722 | SDK/network |
| input | mbedtls.a : sha3.obj (.text.mbedtls_sha3_update) in .text [load/run] | 7,628 | SDK/network |

#### TCM_DRAM_NON_SECURE

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.dtcm_dma` | 32,640 | display: 32,640 |
| output (load/run) | `.bss` | 18,797 | LVGL: 28; RTOS: 1,860; SDK/driver: 8,730; SDK/network: 3,805; SIV OTA: 1,234; assets: 84; display: 1,037; platform: 1,853; runtime: 166 |
| output (load/run) | `.data` | 3,981 | RTOS: 794; SDK/driver: 437; SDK/network: 497; SIV OTA: 4; UI: 412; assets: 136; bench/test-only: 32; display: 224; platform: 1,122; runtime: 323 |
| input | lcd_buffers.obj (.dtcm_dma) in .dtcm_dma [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.bss.gl_PSA_Key) in .bss [load/run] | 3,304 | SDK/driver |
| input | ti_drivers_config.obj (.bss.volatileAllocBuffer) in .bss [load/run] | 2,760 | SDK/driver |
| input | hsmddk_cc35xx_its.a : tfm_internal_trusted_storage.c.obj (.bss.asset_data) in .bss [load/run] | 1,600 | SDK/network |
| input | ota_verify.obj (.bss.ota_verify_command.out) in .bss [load/run] | 1,232 | SIV OTA |
| input | <linker> (.common:lv_global) in .bss [load/run] | 528 | SDK/driver |
| input | ti_drivers_config.obj (.bss.SPIWFF3DMA_objects) in .bss [load/run] | 528 | SDK/driver |
| input | ti_freertos_config.obj (.bss.vApplicationGetIdleTaskMemory.uxIdleTaskStack) in .bss [load/run] | 512 | RTOS |

#### CONNECTIVITY_SHARED_M

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.connectivity_shared_status_section` | 132 | SDK/network: 132 |
| input | wifi_platform_cc35xx.a : bus_hif.c.obj (.connectivity_shared_status_section) in .connectivity_shared_status_section [load/run] | 132 | SDK/network |

#### DRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.internalRAM.bss` | 280,897 | LVGL: 65,536; SDK/driver: 21,509; SDK/network: 1,848; assets: 96,128; display: 65,568; platform: 27,305; runtime: 7; wifi/app: 2,996 |
| output (load/run) | `.wifi_ram` | 180,805 | SDK/driver: 89,088; SDK/network: 5,643; assets: 40,044; runtime: 10; wifi/app: 46,020 |
| output (load/run) | `.ota_ram` | 17,792 | SDK/driver: 716; SIV OTA: 17,076 |
| output (load/run) | `.internalRAM` | 16,384 | platform: 16,384 |
| output (load/run) | `.internalRAM.data` | 2,608 | SDK/driver: 14; SDK/network: 2,592; runtime: 2 |
| output (load/run) | `.stack` | 2,048 | runtime: 2,048 |
| input | asset_player.obj (.internalRAM.bss.assets) in .internalRAM.bss [load/run] | 92,176 | assets |
| input | <linker> (.common:ram_heap) in .wifi_ram [load/run] | 80,095 | SDK/driver |
| input | lvgl_stdlib_builtin_lv_mem_core_builtin.obj (.internalRAM.bss.lvgl) in .internalRAM.bss [load/run] | 65,536 | LVGL |
| input | web.obj (.bss.web_response) in .wifi_ram [load/run] | 41,024 | wifi/app |
| input | asset_service.obj (.bss.asset_service_snapshot) in .wifi_ram [load/run] | 40,000 | assets |
| input | lcd_buffers.obj (.internalRAM.bss.bands) in .internalRAM.bss [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.internalRAM.bss) in .internalRAM.bss [load/run] | 18,608 | SDK/driver |
| input | st7789.obj (.internalRAM.bss.lcd) in .internalRAM.bss [load/run] | 16,544 | display |

#### ASSET_HANDOFF

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_save_request` | 32 | assets: 32 |
| input | asset_flash_store.obj (.asset_save_request) in .asset_save_request [load/run] | 32 | assets |

#### PSRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_psram` | 6,482,816 | assets: 6,482,816 |
| output (load/run) | `.asset_ring` | 1,048,576 | assets: 1,048,576 |
| output (load/run) | `.bench_psram` | 525,376 | bench/test-only: 525,376 |
| output (load/run) | `.externalRAM.rtos_heap` | 327,680 | RTOS: 327,680 |
| output (load/run) | `.psram_boot_scratch` | 4,096 | runtime: 4,096 |
| output (load/run) | `.asset_psram_hdr` | 64 | assets: 64 |
| input | asset_player.obj (.asset_psram) in .asset_psram [load/run] | 6,482,816 | assets |
| input | asset_xflash.obj (.asset_ring) in .asset_ring [load/run] | 1,048,576 | assets |
| input | sys_stats.obj (.bench_psram) in .bench_psram [load/run] | 525,376 | bench/test-only |
| input | ti_freertos_config.obj (.bss.ucHeap) in .externalRAM.rtos_heap [load/run] | 327,680 | RTOS |
| input | <linker> (padding/reservation) in .psram_boot_scratch [load/run] | 4,096 | runtime |
| input | asset_player.obj (.asset_psram_hdr) in .asset_psram_hdr [load/run] | 64 | assets |

<!-- END GENERATED MEMORY MAP -->

## Standalone SIV2 demo

The standalone SIV2 builds have their own flash layout and map audit.
Their 17,420-byte update buffer section is in DMEM, and PSRAM holds the
16,384-byte benchmark source. The measured comparison against SIV1, slot
headroom and audited addresses are in [SIV OTA memory and scale](siv-ota.md#memory-and-scale).
