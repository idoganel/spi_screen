# Memory map

Date: 2026-11-17
Commit: `9553341` (working tree)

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

<!-- BEGIN GENERATED MEMORY MAP -->

## Regions

All sizes are bytes; **HIGH** means above 90% used. Names are as printed
by TI (some shared-region names are truncated). Reserved wireless/peripheral
and off-target LOG regions are not application RAM. The 1-byte PSRAM region
in `=0` is a linker placeholder, not usable memory.

| Region | Origin | wifi0 (A2+F3) size | wifi0 (A2+F3) used | wifi0 (A2+F3) free | wifi0 (A2+F3) % used |
| --- | --- | --- | --- | --- | --- |
| CRAM | 0x00000000 | 32,768 | 14,072 | 18,696 | 42.94% |
| FLASH_INT_VEC | 0x14000000 | 9,216 | 8,468 | 748 | 91.88% **HIGH** |
| FLASH | 0x14002400 | 3,116,032 | 1,932,208 | 1,183,824 | 62.01% |
| TCM_DRAM_NON_SECURE | 0x20000000 | 65,535 | 54,528 | 11,007 | 83.20% |
| CONNECTIVITY_SHARED_M | 0x28000000 | 256 | 0 | 256 | 0.00% |
| BOOT_REPORT_SHARED_ME | 0x28000100 | 3,248 | 0 | 3,248 | 0.00% |
| DRAM | 0x28000db0 | 520,784 | 256,416 | 264,368 | 49.24% |
| PSRAM | 0x60000000 | 8,388,608 | 8,388,608 | 0 | 100.00% **HIGH** |
| LOG_DATA | 0x90000000 | 262,144 | 0 | 262,144 | 0.00% |
| LOG_PTR | 0x94000008 | 262,144 | 0 | 262,144 | 0.00% |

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

### wifi0 (A2+F3)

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
| output (load/run) | `.asset_flash` | 1,464,608 | assets: 1,464,598; runtime: 10 |
| output (load/run) | `.rodata` | 295,600 | LVGL: 134,143; RTOS: 57; SDK/driver: 1,627; UI: 155,646; assets: 1,165; bench/test-only: 148; display: 1,863; platform: 644; runtime: 307 |
| output (load/run) | `.text` | 157,888 | LVGL: 108,320; RTOS: 8,594; SDK/driver: 13,588; UI: 2,766; assets: 5,548; bench/test-only: 980; display: 6,328; platform: 2,720; runtime: 9,044 |
| output (load) | `.TI.ramfunc` | 13,796 | LVGL: 11,848; SDK/driver: 1,882; display: 48; runtime: 18 |
| output (load/run) | `.cinit` | 212 | runtime: 212 |
| output (load/run) | `.text.__TI` | 88 | runtime: 88 |
| output (load/run) | `.binit` | 16 | runtime: 16 |
| input | asset_blob.obj (.asset_flash) in .asset_flash [load/run] | 1,464,598 | assets |
| input | ui_fan_atlas.obj (.rodata.ui_fan_atlas) in .rodata [load/run] | 155,520 | UI |
| input | lvgl_font_lv_font_montserrat_48.obj (.rodata.glyph_bitmap) in .rodata [load/run] | 91,912 | LVGL |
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
| output (load/run) | `.data` | 1,456 | RTOS: 741; SDK/driver: 175; UI: 200; assets: 80; bench/test-only: 32; display: 136; platform: 88; runtime: 4 |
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

#### PSRAM

| Kind | Contributor | Bytes | Classification |
| --- | --- | ---: | --- |
| output (load/run) | `.asset_psram` | 8,384,512 | assets: 8,384,512 |
| output (load/run) | `.psram_boot_scratch` | 4,096 | runtime: 4,096 |
| input | asset_player.obj (.asset_psram) in .asset_psram [load/run] | 8,384,512 | assets |
| input | <linker> (padding/reservation) in .psram_boot_scratch [load/run] | 4,096 | runtime |

<!-- END GENERATED MEMORY MAP -->
