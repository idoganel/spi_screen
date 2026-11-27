#include "video_prefetch.h"
#if CC35_VIDEO_PREFETCH
#include "bringup.h"
#include <stdio.h>
#include <string.h>

#if CC35_VIDEO_PREFETCH == 2
#include <FreeRTOS.h>
#include <task.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/power/PowerWFF3.h>
#include <ti/devices/cc35xx/driverlib/xip.h>
#include <ti/devices/cc35xx/inc/hw_host_xip.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_soc_aon.h>
#include <ti/devices/cc35xx/inc/hw_systim.h>
#include <ti/devices/cc35xx/inc/hw_types.h>

#define VIDEO_PREFETCH_REG(offset) HWREG(HOST_XIP_REGS_BASE + (offset))
#define VIDEO_PREFETCH_ACTIVE (HOST_XIP_UDNSSTA_JSTA | HOST_XIP_UDNSSTA_JINPROG)
#define VIDEO_PREFETCH_SLOTS 2u

static const uint16_t video_prefetch_config[] = {
    HOST_XIP_O_UDNSCFG0, HOST_XIP_O_UDNSCFG1, HOST_XIP_O_UDNSCFG2, HOST_XIP_O_UDNSCFG3
};
static uint32_t video_prefetch_saved[4], video_prefetch_started;
static const uint8_t *video_prefetch_pending;
static unsigned video_prefetch_slot;
static int video_prefetch_poisoned;
#else
#define VIDEO_PREFETCH_SLOTS 1u
#endif

/* The SDK SPI path reserves an extra 16 KiB RX band. Keep both experiments
 * linkable in the SIV build and decode oversized inputs from PSRAM. */
#if CC35_LCD_DMA_SDK
#define VIDEO_PREFETCH_SLOT_BYTES (8192u / VIDEO_PREFETCH_SLOTS)
#elif CC35_VIDEO_PREFETCH == 2
#define VIDEO_PREFETCH_SLOT_BYTES 8192u
#else
#define VIDEO_PREFETCH_SLOT_BYTES ASSET_BAND_BYTES
#endif

static uint8_t video_prefetch_dmem[VIDEO_PREFETCH_SLOTS][VIDEO_PREFETCH_SLOT_BYTES]
    __attribute__((section(".internalRAM.bss.assets"), aligned(32)));
static const uint8_t *video_prefetch_pack;
static size_t video_prefetch_size;
static uint32_t video_prefetch_copies, video_prefetch_hits, video_prefetch_fallbacks;
static uint32_t video_prefetch_errors;

#if CC35_VIDEO_PREFETCH == 2
static uint32_t video_prefetch_time(void) { return HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U); }

static int video_prefetch_quiet(void)
{
    uint32_t status = VIDEO_PREFETCH_REG(HOST_XIP_O_UDNSSTA);
    uint32_t writes = VIDEO_PREFETCH_REG(HOST_XIP_O_UDNSSTA1);
    return !(status & (VIDEO_PREFETCH_ACTIVE | HOST_XIP_UDNSSTA_RDWRDSLFT_M)) &&
           !(writes & (HOST_XIP_UDNSSTA1_WRWRDSLFT_M | HOST_XIP_UDNSSTA1_WRDOFST_M));
}

static int video_prefetch_start(const asset_block_t *block, unsigned slot)
{
    uintptr_t source = (uintptr_t)block->data;
    unsigned prefix = source & 3u;
    uint32_t bytes = (block->size + prefix + 3u) & ~3u;
    size_t offset = source - prefix - (uintptr_t)video_prefetch_pack;
    if (bytes > VIDEO_PREFETCH_SLOT_BYTES || offset >= video_prefetch_size ||
        bytes > video_prefetch_size - offset || video_prefetch_poisoned ||
        !(HWREG(SOC_AON_BASE + SOC_AON_O_FWXIPUDMANS) & SOC_AON_FWXIPUDMANS_M33NS) ||
        !video_prefetch_quiet()) { return -1; }

    /* The console is the sole NS owner. The engine arbitrates with secure
     * jobs, which the SDK owns. Never clear or restore their registers. */
    Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);
    for (unsigned i = 0; i < 4; ++i) {
        video_prefetch_saved[i] = VIDEO_PREFETCH_REG(video_prefetch_config[i]);
    }
    video_prefetch_started = video_prefetch_time();
    __asm volatile ("dsb" ::: "memory");
    if (XIPStartUDMATransaction((const uint32_t *)(source - prefix),
            (uint32_t *)video_prefetch_dmem[slot], bytes / 4, XIP_UDMA_DIRECTION_EXT_TO_INT,
            XIP_UDMA_NON_SECURE_CHANNEL) != XIP_UDMA_JOB_STARTED) {
        Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
        return -1;
    }
    video_prefetch_slot = slot;
    video_prefetch_pending = block->data;
    return 0;
}

static int video_prefetch_wait(void)
{
    int ok = 0;
    do {
        if (VIDEO_PREFETCH_REG(HOST_XIP_O_UDNSIRQ) & HOST_XIP_UDNSIRQ_JIRQSTA_M) { break; }
        if (video_prefetch_quiet()) { ok = 1; break; }
        if (video_prefetch_time() - video_prefetch_started > 100u) { vTaskDelay(1); }
    } while (video_prefetch_time() - video_prefetch_started < 5000u);
    VIDEO_PREFETCH_REG(HOST_XIP_O_UDNSCTL1) = HOST_XIP_UDNSCTL1_JCLR;
    uint32_t abort_start = video_prefetch_time();
    while (!video_prefetch_quiet()) {
        if (video_prefetch_time() - abort_start >= 5000u) {
            video_prefetch_poisoned = 1;
            break;
        }
        vTaskDelay(1);
    }
    if (!video_prefetch_poisoned) {
        for (unsigned i = 0; i < 4; ++i) {
            VIDEO_PREFETCH_REG(video_prefetch_config[i]) = video_prefetch_saved[i];
        }
    } else { ok = 0; }
    __asm volatile ("dsb" ::: "memory");
    Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
    video_prefetch_pending = NULL;
    if (!ok) { ++video_prefetch_errors; }
    return ok;
}
#endif

void video_prefetch_begin(const uint8_t *pack, size_t size)
{
    video_prefetch_pack = pack;
    video_prefetch_size = size;
    video_prefetch_copies = video_prefetch_hits = video_prefetch_fallbacks = video_prefetch_errors = 0;
}

static int video_prefetch_mapped(const asset_block_t *block)
{
    size_t offset = (uintptr_t)block->data - (uintptr_t)video_prefetch_pack;
    return block->codec == ASSET_LZ4 && offset < video_prefetch_size &&
           block->size <= video_prefetch_size - offset;
}

void video_prefetch_prepare(const asset_entry_t *entry, uint32_t frame, unsigned band, asset_block_t *block)
{
    unsigned current = 0;
#if CC35_VIDEO_PREFETCH == 2
    int hit = 0;
    if (video_prefetch_pending) {
        int expected = block->data == video_prefetch_pending;
        current = video_prefetch_slot;
        int ready = video_prefetch_wait();
        hit = ready && expected;
        if (!ready && expected) { ++video_prefetch_fallbacks; }
    }
    if (hit) {
        block->data = video_prefetch_dmem[current] + ((uintptr_t)block->data & 3u);
        ++video_prefetch_hits;
    } else if (!video_prefetch_poisoned && video_prefetch_mapped(block) &&
               block->size <= VIDEO_PREFETCH_SLOT_BYTES) {
        memcpy(video_prefetch_dmem[current], block->data, block->size);
        block->data = video_prefetch_dmem[current];
        ++video_prefetch_copies;
    }
    if (entry && band + 1 < entry->blocks_per_frame) {
        asset_block_t next;
        if (!asset_entry_block(entry, frame, band + 1, &next) && video_prefetch_mapped(&next) &&
            video_prefetch_start(&next, current ^ 1u)) { ++video_prefetch_fallbacks; }
    }
#else
    (void)entry;
    (void)frame;
    (void)band;
    if (video_prefetch_mapped(block)) {
        if (block->size <= VIDEO_PREFETCH_SLOT_BYTES) {
            memcpy(video_prefetch_dmem[current], block->data, block->size);
            block->data = video_prefetch_dmem[current];
            ++video_prefetch_copies;
        } else { ++video_prefetch_fallbacks; }
    }
#endif
}

void video_prefetch_finish(void)
{
#if CC35_VIDEO_PREFETCH == 2
    if (video_prefetch_pending) { (void)video_prefetch_wait(); }
#endif
}

void video_prefetch_report(void)
{
    char line[160];
    snprintf(line, sizeof(line), "ASSET PREFETCH cpu_copies=%lu udma_hits=%lu fallbacks=%lu errors=%lu quarantined=%u\r\n",
             (unsigned long)video_prefetch_copies, (unsigned long)video_prefetch_hits,
             (unsigned long)video_prefetch_fallbacks, (unsigned long)video_prefetch_errors,
#if CC35_VIDEO_PREFETCH == 2
             (unsigned)video_prefetch_poisoned
#else
             0u
#endif
    );
    cc35_console_write(line);
}
#endif
