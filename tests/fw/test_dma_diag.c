#include "st7789_diag.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void)
{
    char text[384], tiny[4];
    st7789_dma_status_t status = {0};
    CHECK(!st7789_tx_step(&status, 0x80, 0, 1));
    CHECK(!st7789_tx_step(&status, ST7789_TX_DMA_DONE, 1, 1));
    CHECK(!st7789_tx_step(&status, ST7789_TX_DMA_DONE, 0, 0));
    CHECK(!st7789_tx_step(&status, 0, 0, 1));
    CHECK(st7789_tx_step(&status, ST7789_TX_DMA_DONE | 1, 0, 1));
    CHECK(status.tx_completed == 1 && status.unexpected == 5 && status.unexpected_bits == 0x181);
    st7789_idle_account(&status, UINT32_MAX - 2, 4);
    st7789_idle_account(&status, 4, 5);
    CHECK(status.idle_wait_max_us == 7);
    status.jobs = UINT32_MAX;
    CHECK(st7789_dma_status_format(text, sizeof(text), &status));
    CHECK(strstr(text, "path=txonly jobs=4294967295 completed=1"));
    CHECK(!st7789_dma_status_format(tiny, sizeof(tiny), &status));
    uint32_t boot = 0x1f0f0f00;
    CHECK(st7789_dma_priority_value(boot, 1, 0, 1) == 0x08000101);
    CHECK(st7789_dma_priority_value(boot, 4, 5, 1) == 0x08050401);
    CHECK(st7789_dma_priority_value(0xa0f0f0fe, 12, 13, 1) == 0xa8fdfcff);
    CHECK(st7789_dma_priority_value(boot, 1, 0, 0) == boot);
    CHECK(st7789_dma_priority_value(boot, 14, 0, 1) == boot);
    CHECK(st7789_dma_priority_value(boot, 1, 1, 1) == boot);
    for (unsigned tx = 0; tx < 14; ++tx) {
        for (unsigned rx = 0; rx < 14; ++rx) {
            uint32_t result = st7789_dma_priority_value(boot, tx, rx, 1);
            if (tx == rx) { CHECK(result == boot); }
            else { CHECK(((result >> 8) & 15u) == tx && ((result >> 16) & 15u) == rx); }
        }
    }
    st7789_dma_event_t event = {0};
    event.address = 0x41a01010; event.channel = 0; event.sta = 0x10000;
    event.dmacr = 0x101; event.pc = 0x14001001;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_START);
    event.sta = 0x402; event.tsta = 0x09120000; event.active = 1;
    event.xpsr = 0x2100001e; event.exc_return = 0xfffffff1;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_FOREIGN);
    CHECK(st7789_dma_event_format(text, sizeof(text), &event));
    CHECK(strstr(text, "kind=ABORT") && strstr(text, "ipsr=30") && strstr(text, "stack=MSP"));
    CHECK(!st7789_dma_event_format(tiny, sizeof(tiny), &event));
    event.pc = 0x14002001;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_OURS);
    event.pc = 0x14002200;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_FOREIGN);
    event.sta = 0; event.dmacr = 0;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_FOREIGN);
    event.exc_return = 0xfffffffd; event.xpsr = 0x21000000;
    memcpy(event.task, "lcd_console", 12);
    CHECK(st7789_dma_event_format(text, sizeof(text), &event));
    CHECK(strstr(text, "kind=INIT?") && strstr(text, "stack=PSP") && strstr(text, "task=lcd_console"));
    event.address = 0x41a00000; event.sta = 0x10000; event.dmacr = 0x101;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_IGNORE);
    event.value = 0x33; event.previous = 0x32;
    CHECK(st7789_dma_classify(&event, 0x14002000, 0x14002200) == ST7789_DMA_CONFIG);
    CHECK(st7789_dma_event_format(text, sizeof(text), &event) && strstr(text, "kind=CONFIG"));
    st7789_dma_trace_t trace = {0};
    st7789_dma_record(&trace.ring, &event, ST7789_DMA_IGNORE);
    CHECK(!trace.ring.count && !trace.ring.starts);
    st7789_dma_record(&trace.ring, &event, ST7789_DMA_CONFIG);
    CHECK(trace.ring.configs == 1 && !trace.ring.foreign && !trace.ring.have_foreign);
    trace.ring.count = trace.ring.next = 0;
    st7789_dma_record(&trace.ring, &event, ST7789_DMA_START);
    CHECK(trace.ring.starts == 1 && !trace.ring.total && !trace.ring.count);
    for (unsigned i = 0; i < 12; ++i) {
        event.time_us = i;
        st7789_dma_record(&trace.ring, &event, i & 1 ? ST7789_DMA_OURS : ST7789_DMA_FOREIGN);
    }
    CHECK(trace.ring.total == 12 && trace.ring.foreign == 6 && trace.ring.count == 8);
    CHECK(trace.ring.have_foreign && trace.ring.last_foreign_us == 10);
    CHECK(st7789_dma_trace_format(text, sizeof(text), 1, &trace) && strstr(text, "us=4 "));
    CHECK(st7789_dma_trace_format(text, sizeof(text), 8, &trace) && strstr(text, "us=11 "));
    CHECK(!st7789_dma_trace_format(text, sizeof(text), 9, &trace));
    CHECK(st7789_dma_trace_format(text, sizeof(text), 0, &trace) && strstr(text, "aborts=12 foreign=6"));
    st7789_snapshot_t first = {0}, last = {0};
    last.elapsed_us = 42; last.trace = trace; last.foreign_age_us = 123;
    st7789_snapshot_keep_first(&first, &last, 0);
    last.elapsed_us = 84; last.trace.ring.foreign = 7;
    st7789_snapshot_keep_first(&first, &last, 1);
    CHECK(first.elapsed_us == 42 && last.elapsed_us == 84 && first.trace.ring.foreign == 6);
    st7789_recovery_t recovery = {2, 1, 1, 1};
    CHECK(st7789_snapshot_format(text, sizeof(text), ST7789_DIAG_REGS + 3, &recovery, &first));
    CHECK(strstr(text, "foreign_valid=1 foreign_age_us=123"));
    CHECK(st7789_snapshot_format(text, sizeof(text), ST7789_DIAG_REGS + 12, &recovery, &first));
    CHECK(strstr(text, "us=11 "));
    CHECK(!st7789_snapshot_format(text, sizeof(text), ST7789_DIAG_REGS + 13, &recovery, &first));
    puts("DMA event decode/format, bounded priority, classifier, ring and first/last retention passed");
    return 0;
}
