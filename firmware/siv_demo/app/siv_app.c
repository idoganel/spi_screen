#include "siv_app.h"
#include "siv_debug.h"
#include "siv_hsm.h"
#include "siv_link.h"
#include "ti_drivers_config.h"

#include <FreeRTOS.h>
#include <task.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_systim.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include <ti/drivers/Board.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/UART2.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t siv_app_work[SIV_WORK_CHUNK] __attribute__((section(".internalRAM.siv_update"), aligned(4)));
static uint8_t siv_app_frame[SIV_FRAME_BYTES] __attribute__((section(".internalRAM.siv_update"), aligned(4)));
uint8_t siv_app_output[SIV_WORK_CHUNK] __attribute__((section(".internalRAM.siv_work"), aligned(4)));

static UART2_Handle siv_app_uart;
static siv_link siv_app_terminal;
static const char *siv_app_terminal_error;

uint32_t siv_app_time_us(void)
{
    /* Unlike the RTOS tick, the hardware counter runs through masked erases. */
    return HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
}

void siv_app_print(const char *fmt, ...)
{
    char line[256];
    va_list args;
    va_start(args, fmt);
    int size = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (size > 0 && (size_t)size < sizeof(line)) {
        size_t sent;
        (void)UART2_write(siv_app_uart, line, (size_t)size, &sent);
    }
}

void siv_app_rebooting(void)
{
    siv_app_print("SIV REBOOT OK\r\n");
    /* Let the last byte leave the UART shifter before resetting clocks. */
    vTaskDelay(pdMS_TO_TICKS(30) + 1);
}

#ifdef SIV_DEBUG_TRACE
static int_fast16_t siv_app_read_status;
static size_t siv_app_read_received;
#endif

#define SIV_APP_FOREVER UINT32_MAX

/* UART2 timeouts are ClockP ticks, which are 1 us on this SDK, not RTOS ticks
 * (measured: a 1000-tick read timed out after 1.02 ms). */
static int siv_app_read(void *p, size_t len, uint32_t timeout_ms)
{
    size_t received = 0;
    uint32_t ticks = timeout_ms == SIV_APP_FOREVER ? UART2_WAIT_FOREVER :
                     (uint32_t)((uint64_t)timeout_ms * 1000u / ClockP_getSystemTickPeriod());
    int_fast16_t status = UART2_readTimeout(siv_app_uart, p, len, &received, ticks);
#ifdef SIV_DEBUG_TRACE
    if (status != UART2_STATUS_SUCCESS || received != len) {
        siv_app_read_status = status;
        siv_app_read_received = received;
    }
#endif
    return status == UART2_STATUS_SUCCESS && received == len;
}

/* A lost byte leaves the rest of a retransmitted frame on the line. The link
 * is stop-and-wait, so silence marks the next frame boundary. */
static void siv_app_resync(void)
{
    uint8_t byte;
    for (unsigned i = 0; i < 4 * SIV_FRAME_BYTES && siv_app_read(&byte, 1, 50); ++i) {
    }
}

static void siv_app_result(const char *verb, const char *reason)
{
    if (reason) {
        siv_app_print("SIV %s FAIL reason=%s\r\n", verb, reason);
    } else {
        siv_app_print("SIV %s OK\r\n", verb);
    }
}

static const char *siv_app_update(const char *line)
{
    int install = !strncmp(line, "INSTALL ", 8);
    if (!install && strncmp(line, "VERIFY ", 7)) {
        return "arguments";
    }
    line += install ? 8 : 7;
    char *end;
    errno = 0;
    uint64_t size = strtoull(line, &end, 10);
    if (*line < '0' || *line > '9' || errno || *end != ' ' || size <= SIV_HEADER_BYTES + SIV_BLOCK) {
        return "size";
    }
    const char *crc_text = end + 1;
    if (strlen(crc_text) != 8 || strspn(crc_text, "0123456789abcdefABCDEF") != 8) {
        return "crc";
    }
    uint32_t expected_crc = (uint32_t)strtoul(crc_text, NULL, 16);
    if (siv_hsm_error()) {
        return siv_hsm_error();
    }
    const uint32_t short_wait = 15000;
    const uint32_t boundary_wait = 185000;
    uint32_t wait = short_wait;
    siv_update update = {0};
    siv_link link = {0};
    siv_fwu_target target = {0};
    siv_fwu fwu = siv_app_updater(&target);
    uint8_t tag[SIV_BLOCK];
    size_t collected = 0;
    uint64_t uart_us = 0, crypto_us = 0;
    uint32_t bytes = 0, slowest = 0;
    const char *reason;
    siv_app_terminal = (siv_link){0};
    siv_app_print("SIV UPDATE READY\r\n");
    for (;;) {
        uint32_t begin = siv_app_time_us();
        int got_frame = siv_app_read(siv_app_frame, 1, wait);
        /* Shorter than the sender's frame timeout, so a short frame is
         * reported before it is sent again. */
        int complete = got_frame && siv_app_read(siv_app_frame + 1, SIV_FRAME_BYTES - 1, 500);
        uart_us += siv_app_time_us() - begin;
        if (!got_frame) {
#ifdef SIV_DEBUG_TRACE
            siv_app_print("SIV DATA read_status=%d received=%u\r\n", (int)siv_app_read_status,
                          (unsigned)siv_app_read_received);
#endif
            UART2_rxDisable(siv_app_uart);
            reason = siv_update_abort(&update, "timeout");
            UART2_rxEnable(siv_app_uart);
            UART2_flushRx(siv_app_uart);
            break;
        }
        size_t chunk = siv_container_chunk(&update.container, update.next);
        size_t len = !link.next ? SIV_HEADER_BYTES : chunk ? SIV_BLOCK + chunk - collected : 0;
        int boundary = len <= SIV_FRAME_PAYLOAD;
        if (!boundary) {
            len = SIV_FRAME_PAYLOAD;
        }
        int status = complete ? siv_link_check(&link, siv_app_frame, len) : SIV_LINK_RETRY;
        if (status != SIV_LINK_NEW) {
            if (status == SIV_LINK_RETRY) {
                siv_app_resync();
            }
            siv_app_print("SIV UPDATE ACK %lu %d\r\n", (unsigned long)link.next, status);
            if (boundary) {
                wait = boundary_wait;
            }
            continue;
        }
        const uint8_t *payload = siv_app_frame + SIV_FRAME_PREFIX;
        reason = NULL;
        if (!link.next) {
            UART2_rxDisable(siv_app_uart);
            if (siv_link_crc(payload, len) != expected_crc) {
                reason = "header_crc";
            } else {
                reason = siv_update_begin(&update, payload, len, size, siv_hsm_backend(), siv_demo_key,
                                          siv_app_work, sizeof(siv_app_work), install ? &fwu : NULL);
            }
            UART2_rxEnable(siv_app_uart);
        } else if (len) {
            size_t skip = 0;
            if (!collected) {
                memcpy(tag, payload, sizeof(tag));
                skip = sizeof(tag);
                collected = skip;
            }
            memcpy(siv_app_work + collected - SIV_BLOCK, payload + skip, len - skip);
            collected += len - skip;
            if (boundary) {
                UART2_rxDisable(siv_app_uart);
                begin = siv_app_time_us();
                uint64_t flash_before = target.flash_us;
                reason = siv_update_chunk(&update, update.next, tag, siv_app_work, chunk);
                uint32_t elapsed = siv_app_time_us() - begin;
                crypto_us += elapsed - (target.flash_us - flash_before);
                if (elapsed > slowest) {
                    slowest = elapsed;
                }
                UART2_rxEnable(siv_app_uart);
                collected = 0;
                if (!reason) {
                    bytes += chunk;
                }
            }
        } else {
            UART2_rxDisable(siv_app_uart);
            reason = siv_update_finish(&update);
            UART2_rxEnable(siv_app_uart);
            siv_link_acknowledge(&link, siv_app_frame);
            siv_app_terminal = link;
            siv_app_terminal_error = reason;
            break;
        }
        if (reason) {
            break;
        }
        siv_link_acknowledge(&link, siv_app_frame);
        wait = boundary ? boundary_wait : short_wait;
        siv_app_print("SIV UPDATE ACK %lu 0\r\n", (unsigned long)(link.next - 1));
    }
    siv_app_print("SIV DATA update chunks=%lu bytes=%lu uart_ms=%lu crypto_ms=%lu flash_ms=%lu "
                  "slowest_ms=%lu start_ms=%lu\r\n", (unsigned long)update.next, (unsigned long)bytes,
                  (unsigned long)(uart_us / 1000), (unsigned long)(crypto_us / 1000),
                  (unsigned long)(target.flash_us / 1000), (unsigned long)(slowest / 1000),
                  (unsigned long)(target.start_us / 1000));
    return reason;
}

static const char *siv_app_command(const char *verb, const char *args)
{
    if (!strcmp(verb, "ECHO")) {
        /* Liveness probe that does not depend on the boot banner. It touches no
         * HSM, flash or FWU state, so a reply proves only the UART and the loop. */
        siv_app_print("SIV DATA echo=%s\r\n", args);
        return NULL;
    }
#ifdef SIV_DEBUG_TRACE
    if (!strcmp(verb, "TICK")) {
        /* Compares the RTOS tick with the hardware microsecond counter. */
        uint32_t t0 = siv_app_time_us();
        TickType_t k0 = xTaskGetTickCount();
        vTaskDelay(1000);
        uint32_t t1 = siv_app_time_us();
        TickType_t k1 = xTaskGetTickCount();
        size_t received = 0;
        uint8_t byte;
        int_fast16_t status = UART2_readTimeout(siv_app_uart, &byte, 1, &received, 1000);
        uint32_t t2 = siv_app_time_us();
        siv_app_print("SIV DATA delay_ticks=%lu delay_us=%lu read_status=%d read_us=%lu tick_us=%lu\r\n",
                      (unsigned long)(k1 - k0), (unsigned long)(t1 - t0), (int)status,
                      (unsigned long)(t2 - t1), (unsigned long)ClockP_getSystemTickPeriod());
        return NULL;
    }
#endif
    if (!strcmp(verb, "UPDATE")) {
        return siv_app_update(args);
    }
    if (*args) {
        return "arguments";
    }
    if (!strcmp(verb, "INFO")) {
        siv_app_print("SIV DATA version=%s build=%s hsm=%s\r\n", SIV_VERSION, SIV_BUILD_ID,
                      siv_hsm_error() ? siv_hsm_error() : "ready");
        siv_app_print("SIV DATA update_work=%p frame=%p ram=DMEM chunk_max=%u\r\n",
                      (void *)siv_app_work, (void *)siv_app_frame, SIV_WORK_CHUNK);
        const void *input, *output;
        siv_hsm_addresses(&input, &output);
        siv_app_print("SIV DATA hsm_in=%p hsm_out=%p ram=DMEM\r\n", (void *)input, (void *)output);
        return siv_app_fwu("INFO");
    }
    if (!strcmp(verb, "KAT")) {
        return siv_app_kat();
    }
    if (!strcmp(verb, "BENCH")) {
        return siv_app_bench();
    }
    return siv_app_fwu(verb);
}

static void siv_app_task(void *arg)
{
    (void)arg;
    siv_debug_stage(3);
    UART2_Params uart;
    UART2_Params_init(&uart);
    uart.baudRate = 115200;
    uart.readReturnMode = UART2_ReadReturnMode_FULL;
    siv_app_uart = UART2_open(CONFIG_UART_CONSOLE, &uart);
    if (!siv_app_uart) {
        siv_debug_stage(9);
        vTaskDelete(NULL);
        return;
    }
    siv_debug_stage(4);
    siv_app_print("SIV BOOT version=%s build=%s\r\n", SIV_VERSION, SIV_BUILD_ID);
    siv_debug_stage(5);
    const char *hsm_error = siv_hsm_open();
    siv_debug_stage(6);
    if (hsm_error) {
        siv_app_print("SIV HSM FAIL reason=%s\r\n", hsm_error);
    } else {
        siv_app_print("SIV HSM OK\r\n");
    }
    char line[96];
    size_t used = 0;
    int invalid = 0;
    siv_debug_stage(7);
    for (;;) {
        uint8_t byte;
        if (!siv_app_read(&byte, 1, used || invalid ? 5000 : SIV_APP_FOREVER)) {
            if (used || invalid) {
                siv_app_print("SIV COMMAND FAIL reason=timeout\r\n");
            }
            used = 0;
            invalid = 0;
            continue;
        }
        if (!invalid && used == 1 && line[0] == 'S' && byte == 'V') {
            /* A lost terminal result can be recovered by replaying the
             * final zero-length frame after the update has returned. */
            siv_app_frame[0] = 'S';
            siv_app_frame[1] = 'V';
            if (siv_app_read(siv_app_frame + 2, SIV_FRAME_BYTES - 2, 15000) &&
                siv_link_check(&siv_app_terminal, siv_app_frame, 0) == SIV_LINK_DUPLICATE) {
                siv_app_result("UPDATE", siv_app_terminal_error);
            } else {
                UART2_flushRx(siv_app_uart);
                siv_app_result("UPDATE", "no_transfer");
            }
            used = 0;
        } else if (byte == '\r') {
            continue;
        } else if (byte == '\n') {
            if (!used && !invalid) {
                continue;
            }
            line[used] = '\0';
            if (invalid || strncmp(line, "SIV ", 4)) {
                siv_app_print("SIV COMMAND FAIL reason=syntax\r\n");
            } else {
                char *verb = line + 4;
                char *args = strchr(verb, ' ');
                if (args) {
                    *args++ = '\0';
                } else {
                    args = verb + strlen(verb);
                }
                /* UART2 keeps RX DMA active even without a read. Disarm it
                 * before any command that can enter a masked flash erase. */
                int receiving = !strcmp(verb, "UPDATE");
                if (!receiving) {
                    UART2_rxDisable(siv_app_uart);
                }
                const char *reason = siv_app_command(verb, args);
                if (!receiving) {
                    UART2_rxEnable(siv_app_uart);
                }
                siv_app_result(*verb ? verb : "COMMAND", reason);
            }
            used = 0;
            invalid = 0;
        } else if (used < sizeof(line) - 1 && byte >= 32 && byte < 127) {
            line[used++] = (char)byte;
        } else {
            invalid = 1;
        }
    }
}

int main(void)
{
    siv_debug_begin();
    Board_init();
    siv_debug_stage(2);
#ifdef SIV_DEBUG_NO_SLEEP
    /* Boot bisect only: the product leaves the sleep policy off, the demo does not. */
    Power_disablePolicy();
#endif
    if (xTaskCreate(siv_app_task, "siv", 3072, NULL, 1, NULL) == pdPASS) {
        vTaskStartScheduler();
    }
    for (;;) {
    }
}
