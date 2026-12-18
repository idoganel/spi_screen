#ifndef CC35_BRINGUP_H
#define CC35_BRINGUP_H
#include <stdint.h>
#include <stddef.h>
/* Task priorities. The product builds with CC35_MEDIA_PRIO=2 by default (makefile); lite
 * keeps 0. With 0: video (console task), LVGL, the stream producer, HTTP and Wi-Fi
 * all share priority 1 and time-slice at the 1 ms tick; audio is 2. CC35_MEDIA_PRIO=1
 * (benchmark experiment, docs/benchmark-experiments.md) lifts the media tasks above
 * HTTP/Wi-Fi so an OTA only gets spare CPU, and audio above them. CC35_MEDIA_PRIO=2
 * (experiment V5) lifts them above the SDK receive path too: Wi-Fi `transport` and lwIP
 * `tcpip` run at 7 (init_host.h:136, lwipopts.h:415), the event thread at 8, and
 * configMAX_PRIORITIES is 10. */
#if defined(CC35_MEDIA_PRIO) && CC35_MEDIA_PRIO == 2
#define CC35_PRIO_MEDIA 8
#define CC35_PRIO_AUDIO 9
#elif defined(CC35_MEDIA_PRIO) && CC35_MEDIA_PRIO
#define CC35_PRIO_MEDIA 2
#define CC35_PRIO_AUDIO 3
#else
#define CC35_PRIO_MEDIA 1
#define CC35_PRIO_AUDIO 2
#endif
/* Let video and audio meet their deadlines, but never run LEDs at idle priority. */
#define CC35_PRIO_LED (CC35_PRIO_MEDIA > 1 ? CC35_PRIO_MEDIA - 1 : 1)
#define CC35_PRIO_SYS_LOG 4
void cc35_start(void (*task)(void *));
void cc35_console_init(void);
#if CC35_FLASH_RADIO_TEST
uint32_t cc35_console_overruns(void);
#endif
void cc35_console_write(const char *text);
int cc35_console_read(uint8_t *byte);
size_t cc35_console_read_bytes(void *bytes, size_t capacity);
int cc35_console_reopen(uint32_t baud);
void cc35_delay_ms(uint32_t ms);
void cc35_memory_report(void);
/* Write the whole D-cache back to memory. PSRAM is write-back cached and the chip
 * has no range flush; call before anything that must be visible after a reset. */
void cc35_cache_flush(void);
/* Soft reset of the whole SoC with PSRAM powered (never returns). */
void cc35_system_reset(void);
#endif
