/*
 * Copyright (c) 2022-2026 Texas Instruments Incorporated
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * * Redistributions of source code must retain the above copyright notice,
 *   this list of conditions and the following disclaimer.
 * * Redistributions in binary form must reproduce the above copyright notice,
 *   this list of conditions and the following disclaimer in the documentation
 *   and/or other materials provided with the distribution.
 * * Neither the name of Texas Instruments Incorporated nor the names of its
 *   contributors may be used to endorse or promote products derived from this
 *   software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
/* Adapted from doom_cc35/SDK empty linker layout. ET PSRAM mode has 64 KiB
 * nonsecure DTCM (SDK template length 0xffff) and 512 KiB internal DRAM. */
#include "ti_build_linker.cmd.toolbox"
--stack_size=2048
--heap_size=0
--entry_point resetISR
--retain "*(.resetVecs)"
--diag_suppress=10063,16011,16012
--diag_remark=10068
MEMORY
{
    FLASH_INT_VEC (RWX) : origin = 0x14000000, length = 0x2400
#ifdef CC35_OTA_LITE_VENDOR_KIB
    /* Mem_cfg leaves FLASH_SIZE at the default OTA size when TI slots shrink.
     * Its app payload size in mem_cfg_extra.txt excludes two GPE sectors. */
    FLASH (RX) : origin = 0x14002400, length = CC35_OTA_LITE_VENDOR_KIB * 1024 + 0x2000 - 0x2400
#else
    /* Toolbox 4.3.23 FLASH_SIZE ignores vendor-specific storage (doom #8).
     * Fixed physical app slot 0x245000..0x400000, including 8 KiB prefix. */
    FLASH (RX) : origin = 0x14002400, length = 0x1bb000 - 0x2400
#endif
    CRAM (RWX) : origin = 0, length = 0x8000
    TCM_DRAM_NON_SECURE (RW) : origin = 0x20000000, length = 0xffff
    CONNECTIVITY_SHARED_MEM (RW) : origin = 0x28000000, length = 0x100
    BOOT_REPORT_SHARED_MEM (RW) : origin = 0x28000100, length = 0xcb0
#ifdef CC35_OTA_LITE_VENDOR_KIB
    DRAM (RWX) : origin = 0x28000db0, length = 0x80000 - 0xdb0 - 128
    LITE_PROFILE_HANDOFF (RW) : origin = 0x2807ff80, length = 128
#else
    DRAM (RWX) : origin = 0x28000db0, length = 0x80000 - 0xdb0 - 32
    ASSET_HANDOFF (RW) : origin = 0x2807ffe0, length = 32
#endif
    PSRAM (RW) : origin = 0x60000000, length = build_linker_toolbox_PSRAM_SIZE
    LOG_DATA (R) : origin = 0x90000000, length = 0x40000
    LOG_PTR (R) : origin = 0x94000008, length = 0x40000
}
st7789_dtcm_begin = start(TCM_DRAM_NON_SECURE);
st7789_dtcm_end = end(TCM_DRAM_NON_SECURE);
st7789_dmem_begin = start(DRAM);
st7789_dmem_end = end(DRAM);
sys_psram_begin = start(PSRAM);
sys_psram_end = end(PSRAM);
#ifdef CC35_OTA_LITE_VENDOR_KIB
sys_psram_reserved = 0;
#else
/* All PSRAM is reserved: scratch, retained header/pack, benchmark metrics,
 * X2's streaming ring and the optional heap. */
#if CC35_XFLASH
sys_psram_ring_reserved = sys_psram_ring_size;
#else
sys_psram_ring_reserved = 0;
#endif
#if CC35_WIFI
sys_psram_reserved = sys_psram_scratch_size + sys_psram_header_size + sys_psram_pack_size + sys_psram_ring_reserved + sys_psram_bench_size + sys_psram_heap_size;
#else
sys_psram_reserved = sys_psram_scratch_size + sys_psram_header_size + sys_psram_pack_size + sys_psram_ring_reserved + sys_psram_bench_size;
#endif
#endif
/* Ordered groups below export actual extents for the runtime MEM command. */
SECTIONS
{
    GROUP {
        .reserved: { . += 0x2000; } (NOLOAD)
        .resetVecs: {} PALIGN(4)
    } > FLASH_INT_VEC
#if CC35_DMA_TRACE
    /* A complete function range, including cold blocks/epilogue, for the
     * imprecise data-watchpoint PC classifier. No labels inside optimized C. */
    .st7789_cancel_trace : {} > FLASH PALIGN(4), RUN_START(st7789_cancel_pc_begin), RUN_END(st7789_cancel_pc_end)
#endif
    .text : > FLASH PALIGN(4)
    .text.__TI : { *(.text.__TI*) } > FLASH PALIGN(4)
    .const : > FLASH PALIGN(4)
    .constdata : > FLASH PALIGN(4)
    .rodata : > FLASH PALIGN(4)
#ifndef CC35_OTA_LITE_VENDOR_KIB
    .asset_flash : {} > FLASH PALIGN(32)
#endif
    .binit : > FLASH PALIGN(4)
    .cinit : > FLASH PALIGN(4)
    .pinit : > FLASH PALIGN(4)
    .init_array : > FLASH PALIGN(4)
    .emb_text : > FLASH PALIGN(4)
    .boot_report_shared_section: { _Boot_report_address = start(BOOT_REPORT_SHARED_MEM); } > BOOT_REPORT_SHARED_MEM, type = NOLOAD
    .connectivity_shared_status_section : {} > CONNECTIVITY_SHARED_MEM, type = NOINIT
    .ramVecs : > CRAM, type = NOLOAD, ALIGN(512)
    .TI.ramfunc : {} load=FLASH, run=CRAM, table(BINIT)
#ifdef CC35_OTA_LITE_VENDOR_KIB
    .lite_profile_request : {} > LITE_PROFILE_HANDOFF, type = NOINIT, ALIGN(32)
#else
    .asset_save_request : {} > ASSET_HANDOFF, type = NOINIT, ALIGN(32)
#endif
#if CC35_WIFI
#ifdef CC35_OTA_LITE_VENDOR_KIB
    .lite_rtos_heap : { *(.bss.ucHeap) } > DRAM, ALIGN(32)
#else
    .externalRAM.rtos_heap : { *(.bss.ucHeap) } > 0x607b0000, ALIGN(32), RUN_SIZE(sys_psram_heap_size)
#endif
    .wifi_ram : {
        wifi*.obj(.bss* .data* .COMMON*)
        web.obj(.bss* .data*)
#ifndef CC35_OTA_LITE_VENDOR_KIB
        asset_service.obj(.bss* .data*)
#endif
        -l"third_party/lwip/lib/ticlang/lwip.a"(.bss* .data* .COMMON*)
        -l"ti/net/wifi_stack/lib/ticlang/wifi_stack.a"(.bss* .data* .COMMON*)
        -l"ti/drivers/net/wifi/wifi_host_driver/lib/ticlang/wifi_host_driver.a"(.bss* .data* .COMMON*)
        -l"ti/drivers/net/wifi/wifi_platform/cc35xx/lib/ticlang/wifi_platform_cc35xx.a"(.bss* .data* .COMMON*)
        -l"third_party/hostap/lib/ticlang/hostap.a"(.bss* .data* .COMMON*)
        -l"third_party/nimble/lib/ticlang/nimble.a"(.bss* .data* .COMMON*)
        -l"ti/net/ble_interface/lib/ticlang/ble_interface.a"(.bss* .data* .COMMON*)
    } > DRAM, ALIGN(32), RUN_END(wifi_dmem_alloc_end)
#endif
    GROUP {
        .dtcm_dma : {} type = NOINIT, ALIGN(32)
        .bss : {} ALIGN(4)
        .data : {} ALIGN(4)
    } > TCM_DRAM_NON_SECURE, RUN_END(st7789_dtcm_alloc_end)
#if CC35_SIV_OTA
    .ota_ram : {
        *(.internalRAM.bss.ota* .internalRAM.siv_hsm)
        *(.bss.AESCMACXXF3_objects .bss.AESCTRXXF3_objects)
        -l"ti/drivers/secure/lib/ticlang/m33f/secure_drivers_cc35xx_mbedtls.a"<HSMXXF3.c.obj>(.bss.operation)
    } > DRAM, ALIGN(8), RUN_SIZE(ota_dmem_bytes)
#endif
    GROUP {
        .internalRAM : {} ALIGN(4)
        .internalRAM.bss : {
            *(.internalRAM.bss*)
            *(.bss.I2SWFF3_objects)
#if CC35_HSM_I2S_TEST
            I2SWFF3.obj(.data* .bss*)
            HSMXXF3.obj(.bss.operation)
            *(.bss.AESCMACXXF3_objects .bss.AESCTRXXF3_objects .bss.SHA2XXF3HSM_objects .bss.RNGXXF3HSM_objects)
#else
            -l"ti/drivers/lib/ticlang/m33f/drivers_cc35xx.a"<I2SWFF3.c.obj>(.data* .bss*)
#endif
        } ALIGN(32)
        .internalRAM.data : {} ALIGN(4)
        .sysmem : {}
        .cio : {}
        .ARM.exidx : {}
        .vtable : {}
        .args : {}
        .stack : {} ALIGN(8)
    } > DRAM, RUN_END(st7789_dmem_alloc_end)
    /* The boot chain overwrites page zero; the pack is never a DMA source.
     * The retained-pack header and the pack bytes must survive a soft reset, so both
     * are NOINIT: no load image, no zero-init or copy record, nothing in the C
     * runtime touches them (tools/fw_audit.py checks the map). The 64-byte header
     * comes first, the pack follows it. */
#ifndef CC35_OTA_LITE_VENDOR_KIB
    .psram_boot_scratch : { . += 4096; } > 0x60000000, type = NOLOAD, RUN_SIZE(sys_psram_scratch_size)
    .asset_psram_hdr : {} > 0x60001000, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_header_size)
    .asset_psram : {} > 0x60001040, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_pack_size)
#if CC35_XFLASH && CC35_WIFI
    .bench_psram : {} > 0x6062f800, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_bench_size)
#elif CC35_XFLASH
    .bench_psram : {} > 0x6067f800, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_bench_size)
#elif CC35_WIFI
    .bench_psram : {} > 0x6072f800, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_bench_size)
#else
    .bench_psram : {} > 0x6077f800, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_bench_size)
#endif
#if CC35_XFLASH
    /* X2: 8 frame slots of 128 KiB for streaming playback from the external flash, the top
     * 1 MiB of the pack region (right below the RTOS heap with Wi-Fi). NOINIT like the pack:
     * nothing clears or copies into it at boot, and nothing retains it across a reset. The
     * pack array in asset_player.c is that much smaller (ASSET_PSRAM_CAPACITY). */
#if CC35_WIFI
    .asset_ring : {} > 0x606b0000, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_ring_size)
#else
    .asset_ring : {} > 0x60700000, type = NOINIT, ALIGN(32), RUN_SIZE(sys_psram_ring_size)
#endif
#endif
#endif
    .externalRAM : > PSRAM
    .externalRAM.bss : > PSRAM
    .externalRAM.data : > PSRAM
    .log_data : > LOG_DATA, type = COPY
    .log_ptr : { *(.log_ptr*) } > LOG_PTR ALIGN(4), type = COPY
}
