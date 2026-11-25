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
    FLASH (RX) : origin = 0x14002400, length = build_linker_toolbox_FLASH_SIZE - 0x2400
    CRAM (RWX) : origin = 0, length = 0x8000
    DTCM (RW) : origin = 0x20000000, length = 0x10000
    CONNECTIVITY_SHARED_MEM (RW) : origin = 0x28000000, length = 0x100
    BOOT_REPORT_SHARED_MEM (RW) : origin = 0x28000100, length = 0xcb0
    DRAM (RWX) : origin = 0x28000db0, length = 0x80000 - 0xdb0
    PSRAM (RW) : origin = 0x60001000, length = build_linker_toolbox_PSRAM_SIZE - 0x1000
    LOG_DATA (R) : origin = 0x90000000, length = 0x40000
    LOG_PTR (R) : origin = 0x94000008, length = 0x40000
}

SECTIONS
{
    GROUP {
        .reserved : { . += 0x2000; } (NOLOAD)
        .resetVecs : {} PALIGN(4)
    } > FLASH_INT_VEC
    .text : > FLASH PALIGN(4)
    .const : > FLASH PALIGN(4)
    .constdata : > FLASH PALIGN(4)
    .rodata : > FLASH PALIGN(4)
    .binit : > FLASH PALIGN(4)
    .cinit : > FLASH PALIGN(4)
    .pinit : > FLASH PALIGN(4)
    .init_array : > FLASH PALIGN(4)
    .emb_text : > FLASH PALIGN(4)
    .boot_report_shared_section : { _Boot_report_address = start(BOOT_REPORT_SHARED_MEM); } > BOOT_REPORT_SHARED_MEM, type = NOLOAD
    .connectivity_shared_status_section : {} > CONNECTIVITY_SHARED_MEM, type = NOINIT
    .ramVecs : > CRAM, type = NOLOAD, ALIGN(512)
    .TI.ramfunc : {} load=FLASH, run=CRAM, table(BINIT)
    .internalRAM.siv_hsm : {} > DRAM, ALIGN(4)
    .internalRAM.siv_update : {} > DRAM, ALIGN(4)
    .internalRAM.siv_work : {} > DRAM, ALIGN(4)
    .internalRAM : {} > DRAM, ALIGN(4)
    .internalRAM.bss : { *(.internalRAM.bss*) *(.bss.AESCTRXXF3_objects) *(.bss.AESCMACXXF3_objects) } > DRAM, ALIGN(4)
    .internalRAM.data : {} > DRAM, ALIGN(4)
    .bss : {} > DRAM, ALIGN(4)
    .data : {} > DRAM, ALIGN(4)
    .sysmem : > DRAM
    .cio : > DRAM
    .ARM.exidx : > DRAM
    .vtable : > DRAM
    .args : > DRAM
    .stack : > DRAM HIGH
    .siv_psram : {} > PSRAM, type = NOINIT, ALIGN(32)
    .log_data : > LOG_DATA, type = COPY
    .log_ptr : { *(.log_ptr*) } > LOG_PTR ALIGN(4), type = COPY
}
