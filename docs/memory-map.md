# Memory map

Date: 2026-11-18
Commit: `3c1606e` (working tree)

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

| Region | Origin | p2-wifi0 size | p2-wifi0 used | p2-wifi0 free | p2-wifi0 % used | p2-wifi1 size | p2-wifi1 used | p2-wifi1 free | p2-wifi1 % used |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| CRAM | 0x00000000 | 32,768 | 14,072 | 18,696 | 42.94% | 32,768 | 14,072 | 18,696 | 42.94% |
| FLASH_INT_VEC | 0x14000000 | 9,216 | 8,468 | 748 | 91.88% **HIGH** | 9,216 | 8,468 | 748 | 91.88% **HIGH** |
| FLASH | 0x14002400 | 1,805,312 | 535,560 | 1,269,752 | 29.67% | 1,805,312 | 1,683,036 | 122,276 | 93.23% **HIGH** |
| TCM_DRAM_NON_SECURE | 0x20000000 | 65,535 | 54,612 | 10,923 | 83.33% | 65,535 | 50,697 | 14,838 | 77.36% |
| CONNECTIVITY_SHARED_M | 0x28000000 | 256 | 0 | 256 | 0.00% | 256 | 132 | 124 | 51.56% |
| BOOT_REPORT_SHARED_ME | 0x28000100 | 3,248 | 0 | 3,248 | 0.00% | 3,248 | 0 | 3,248 | 0.00% |
| DRAM | 0x28000db0 | 520,752 | 256,416 | 264,336 | 49.24% | 520,752 | 465,797 | 54,955 | 89.45% |
| ASSET_HANDOFF | 0x2807ffe0 | 32 | 32 | 0 | 100.00% **HIGH** | 32 | 32 | 0 | 100.00% **HIGH** |
| PSRAM | 0x60000000 | 8,388,608 | 8,388,608 | 0 | 100.00% **HIGH** | 8,388,608 | 8,388,608 | 0 | 100.00% **HIGH** |
| LOG_DATA | 0x90000000 | 262,144 | 0 | 262,144 | 0.00% | 262,144 | 0 | 262,144 | 0.00% |
| LOG_PTR | 0x94000008 | 262,144 | 0 | 262,144 | 0.00% | 262,144 | 0 | 262,144 | 0.00% |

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

### p2-wifi0

#### CRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (run) | `.TI.ramfunc` | 13,796 | LVGL: 11,848; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.ramVecs` | 276 | SDK/driver: 276 |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565_swapped.obj (.TI.ramfunc) in .TI.ramfunc [run] | 3,130 | LVGL |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,808 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_mask.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,606 | LVGL |
| input | drivers_cc35xx.a : FlashWFF3.c.obj (.TI.ramfunc) in .TI.ramfunc [run] | 1,268 | SDK/driver |
| input | lvgl_misc_lv_math.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_stdlib_builtin_lv_string_builtin.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_draw_lv_draw_label.obj (.TI.ramfunc) in .TI.ramfunc [run] | 418 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_letter.obj (.TI.ramfunc) in .TI.ramfunc [run] | 412 | LVGL |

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
| output (load/run) | `.rodata` | 297,008 | LVGL: 134,143; RTOS: 57; SDK/driver: 1,627; UI: 155,646; assets: 2,473; bench/test-only: 148; display: 1,863; platform: 748; runtime: 303 |
| output (load/run) | `.text` | 162,048 | LVGL: 108,320; RTOS: 8,594; SDK/driver: 13,676; UI: 2,766; assets: 9,340; bench/test-only: 980; display: 6,328; platform: 2,998; runtime: 9,032; wifi/app: 14 |
| output (load/run) | `.asset_flash` | 62,368 | assets: 62,358; runtime: 10 |
| output (load) | `.TI.ramfunc` | 13,796 | LVGL: 11,848; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.cinit` | 236 | runtime: 236 |
| output (load/run) | `.text.__TI` | 88 | runtime: 88 |
| output (load/run) | `.binit` | 16 | runtime: 16 |
| input | ui_fan_atlas.obj (.rodata.ui_fan_atlas) in .rodata [load/run] | 155,520 | UI |
| input | lvgl_font_lv_font_montserrat_48.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 91,912 | LVGL |
| input | asset_blob.obj (.asset_flash) in .asset_flash [load/run] | 62,358 | assets |
| input | lvgl_font_lv_font_montserrat_20.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 16,986 | LVGL |
| input | lvgl_font_lv_font_montserrat_14.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 8,832 | LVGL |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565_swapped.obj (.TI.ramfunc) in .TI.ramfunc [load] | 3,130 | LVGL |
| input | lvgl_font_lv_font_montserrat_14.obj (.rodata.kern_class_values) in .rodata [load/run] | 2,989 | LVGL |
| input | lvgl_font_lv_font_montserrat_20.obj (.rodata.kern_class_values) in .rodata [load/run] | 2,989 | LVGL |

#### TCM_DRAM_NON_SECURE

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.dtcm_dma` | 32,640 | display: 32,640 |
| output (load/run) | `.bss` | 20,428 | RTOS: 18,140; SDK/driver: 1,543; assets: 84; display: 317; platform: 344 |
| output (load/run) | `.data` | 1,540 | RTOS: 741; SDK/driver: 175; UI: 200; assets: 136; bench/test-only: 32; display: 136; platform: 116; runtime: 4 |
| input | lcd_buffers.obj (.dtcm_dma) in .dtcm_dma [load/run] | 32,640 | display |
| input | ti_freertos_config.obj (.bss.ucHeap) in .bss [load/run] | 16,384 | RTOS |
| input | <linker> (.common:lv_global) in .bss [load/run] | 520 | SDK/driver |
| input | ti_freertos_config.obj (.bss.vApplicationGetIdleTaskMemory.uxIdleTaskStack) in .bss [load/run] | 512 | RTOS |
| input | ti_freertos_config.obj (.bss.vApplicationGetTimerTaskMemory.uxTimerTaskStack) in .bss [load/run] | 512 | RTOS |
| input | ti_drivers_config.obj (.bss.UART2WFF3_objects) in .bss [load/run] | 400 | SDK/driver |
| input | ti_freertos_config.obj (.bss.prvCheckForValidListAndQueue.ucStaticTimerQueueStorage) in .bss [load/run] | 320 | RTOS |
| input | ti_freertos_config.obj (.data.HwiP_dispatchTable) in .data [load/run] | 276 | RTOS |

#### DRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.internalRAM.bss` | 254,352 | LVGL: 65,536; SDK/driver: 13,020; assets: 91,024; display: 81,952; platform: 2,817; runtime: 3 |
| output (load/run) | `.stack` | 2,048 | runtime: 2,048 |
| output (load/run) | `.internalRAM.data` | 16 | SDK/driver: 14; runtime: 2 |
| input | asset_player.obj (.internalRAM.bss.assets) in .internalRAM.bss [load/run] | 91,024 | assets |
| input | lvgl_stdlib_builtin_lv_mem_core_builtin.obj (.internalRAM.bss.lvgl) in .internalRAM.bss [load/run] | 65,536 | LVGL |
| input | st7789.obj (.internalRAM.bss.lcd) in .internalRAM.bss [load/run] | 32,928 | display |
| input | lcd_buffers.obj (.internalRAM.bss.bands) in .internalRAM.bss [load/run] | 32,640 | display |
| input | lvport.obj (.internalRAM.bss.lvstack) in .internalRAM.bss [load/run] | 12,288 | display |
| input | ti_drivers_config.obj (.internalRAM.bss) in .internalRAM.bss [load/run] | 10,272 | SDK/driver |
| input | lvport.obj (.internalRAM.bss.lvresponse) in .internalRAM.bss [load/run] | 4,096 | display |
| input | input.obj (.internalRAM.bss.inputstack) in .internalRAM.bss [load/run] | 2,048 | platform |

#### ASSET_HANDOFF

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_save_request` | 32 | assets: 32 |
| input | asset_flash_store.obj (.asset_save_request) in .asset_save_request [load/run] | 32 | assets |

#### PSRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_psram` | 8,384,448 | assets: 8,384,448 |
| output (load/run) | `.psram_boot_scratch` | 4,096 | runtime: 4,096 |
| output (load/run) | `.asset_psram_hdr` | 64 | assets: 64 |
| input | asset_player.obj (.asset_psram) in .asset_psram [load/run] | 8,384,448 | assets |
| input | <linker> (padding/reservation) in .psram_boot_scratch [load/run] | 4,096 | runtime |
| input | asset_player.obj (.asset_psram_hdr) in .asset_psram_hdr [load/run] | 64 | assets |

### p2-wifi1

#### CRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (run) | `.TI.ramfunc` | 13,796 | LVGL: 11,848; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.ramVecs` | 276 | SDK/driver: 276 |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565_swapped.obj (.TI.ramfunc) in .TI.ramfunc [run] | 3,130 | LVGL |
| input | lvgl_draw_sw_blend_lv_draw_sw_blend_to_rgb565.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,808 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_mask.obj (.TI.ramfunc) in .TI.ramfunc [run] | 2,606 | LVGL |
| input | drivers_cc35xx.a : FlashWFF3.c.obj (.TI.ramfunc) in .TI.ramfunc [run] | 1,268 | SDK/driver |
| input | lvgl_misc_lv_math.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_stdlib_builtin_lv_string_builtin.obj (.TI.ramfunc) in .TI.ramfunc [run] | 460 | LVGL |
| input | lvgl_draw_lv_draw_label.obj (.TI.ramfunc) in .TI.ramfunc [run] | 418 | LVGL |
| input | lvgl_draw_sw_lv_draw_sw_letter.obj (.TI.ramfunc) in .TI.ramfunc [run] | 412 | LVGL |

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
| output (load/run) | `.text` | 1,091,488 | LVGL: 108,320; RTOS: 11,238; SDK/driver: 60,426; SDK/network: 862,946; UI: 2,766; assets: 12,030; bench/test-only: 980; display: 6,328; platform: 5,118; runtime: 15,956; wifi/app: 5,380 |
| output (load/run) | `.rodata` | 508,704 | LVGL: 134,143; RTOS: 81; SDK/driver: 5,330; SDK/network: 204,904; UI: 155,646; assets: 2,957; bench/test-only: 148; display: 1,863; platform: 1,181; runtime: 637; wifi/app: 1,814 |
| output (load/run) | `.asset_flash` | 62,368 | assets: 62,358; runtime: 10 |
| output (load) | `.TI.ramfunc` | 13,796 | LVGL: 11,848; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.text.__TI` | 3,732 | runtime: 3,732 |
| output (load/run) | `.cinit` | 2,932 | runtime: 2,932 |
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
| output (load/run) | `.bss` | 15,376 | RTOS: 1,836; SDK/driver: 8,830; SDK/network: 3,805; assets: 84; display: 317; platform: 340; runtime: 164 |
| output (load/run) | `.data` | 2,681 | RTOS: 774; SDK/driver: 437; SDK/network: 497; UI: 200; assets: 136; bench/test-only: 32; display: 136; platform: 148; runtime: 321 |
| input | lcd_buffers.obj (.dtcm_dma) in .dtcm_dma [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.bss.gl_PSA_Key) in .bss [load/run] | 3,304 | SDK/driver |
| input | ti_drivers_config.obj (.bss.volatileAllocBuffer) in .bss [load/run] | 2,760 | SDK/driver |
| input | hsmddk_cc35xx_its.a : tfm_internal_trusted_storage.c.obj (.bss.asset_data) in .bss [load/run] | 1,600 | SDK/network |
| input | secure_drivers_cc35xx_mbedtls.a : HSMXXF3.c.obj (.bss.operation) in .bss [load/run] | 524 | SDK/driver |
| input | <linker> (.common:lv_global) in .bss [load/run] | 520 | SDK/driver |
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
| output (load/run) | `.internalRAM.bss` | 267,532 | LVGL: 65,536; SDK/driver: 21,356; SDK/network: 1,848; assets: 91,024; display: 81,952; platform: 2,817; runtime: 3; wifi/app: 2,996 |
| output (load/run) | `.wifi_ram` | 177,221 | SDK/driver: 89,088; SDK/network: 5,643; assets: 40,044; runtime: 10; wifi/app: 42,436 |
| output (load/run) | `.internalRAM` | 16,384 | platform: 16,384 |
| output (load/run) | `.internalRAM.data` | 2,608 | SDK/driver: 14; SDK/network: 2,592; runtime: 2 |
| output (load/run) | `.stack` | 2,048 | runtime: 2,048 |
| input | asset_player.obj (.internalRAM.bss.assets) in .internalRAM.bss [load/run] | 91,024 | assets |
| input | <linker> (.common:ram_heap) in .wifi_ram [load/run] | 80,095 | SDK/driver |
| input | lvgl_stdlib_builtin_lv_mem_core_builtin.obj (.internalRAM.bss.lvgl) in .internalRAM.bss [load/run] | 65,536 | LVGL |
| input | web.obj (.bss.web_response) in .wifi_ram [load/run] | 41,024 | wifi/app |
| input | asset_service.obj (.bss.asset_service_snapshot) in .wifi_ram [load/run] | 40,000 | assets |
| input | st7789.obj (.internalRAM.bss.lcd) in .internalRAM.bss [load/run] | 32,928 | display |
| input | lcd_buffers.obj (.internalRAM.bss.bands) in .internalRAM.bss [load/run] | 32,640 | display |
| input | ti_drivers_config.obj (.internalRAM.bss) in .internalRAM.bss [load/run] | 18,608 | SDK/driver |

#### ASSET_HANDOFF

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_save_request` | 32 | assets: 32 |
| input | asset_flash_store.obj (.asset_save_request) in .asset_save_request [load/run] | 32 | assets |

#### PSRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_psram` | 8,056,768 | assets: 8,056,768 |
| output (load/run) | `.externalRAM.rtos_heap` | 327,680 | RTOS: 327,680 |
| output (load/run) | `.psram_boot_scratch` | 4,096 | runtime: 4,096 |
| output (load/run) | `.asset_psram_hdr` | 64 | assets: 64 |
| input | asset_player.obj (.asset_psram) in .asset_psram [load/run] | 8,056,768 | assets |
| input | ti_freertos_config.obj (.bss.ucHeap) in .externalRAM.rtos_heap [load/run] | 327,680 | RTOS |
| input | <linker> (padding/reservation) in .psram_boot_scratch [load/run] | 4,096 | runtime |
| input | asset_player.obj (.asset_psram_hdr) in .asset_psram_hdr [load/run] | 64 | assets |

<!-- END GENERATED MEMORY MAP -->
