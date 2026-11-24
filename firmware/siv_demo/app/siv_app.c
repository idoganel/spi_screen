#include "siv_app.h"
#include "siv_hsm.h"
#include "siv_install.h"
#include "ti_drivers_config.h"

#include <FreeRTOS.h>
#include <task.h>
#include <ti/drivers/Board.h>
#include <ti/drivers/UART2.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

uint8_t siv_app_staged[SIV_CONTAINER_MAX] __attribute__((section(".siv_psram"), aligned(32)));
uint8_t siv_app_work[SIV_WORK_CHUNK] __attribute__((section(".internalRAM.siv_work"), aligned(4)));
uint8_t siv_app_output[SIV_WORK_CHUNK] __attribute__((section(".internalRAM.siv_work"), aligned(4)));

static UART2_Handle siv_app_uart;
static size_t siv_app_size;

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

static int siv_app_read(void *p, size_t len, TickType_t timeout)
{
    size_t received;
    return UART2_readTimeout(siv_app_uart, p, len, &received, timeout) == UART2_STATUS_SUCCESS && received == len;
}

static uint32_t siv_app_crc(uint32_t crc, const uint8_t *data, size_t len)
{
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static const char *siv_app_load(const char *line)
{
    enum { CHUNK = 1024, HEADER = 8, TRAILER = 4 };
    unsigned long size, expected_crc;
    char extra;
    size_t offset = 0;
    uint32_t sequence = 0, crc = 0;
    const TickType_t timeout = pdMS_TO_TICKS(15000);
    siv_app_size = 0;
    if (sscanf(line, "%lu %lx %c", &size, &expected_crc, &extra) != 2 || size < 32 || size > SIV_CONTAINER_MAX) {
        return "size";
    }
    siv_app_print("SIV LOAD READY\r\n");
    for (;;) {
        const uint8_t *header = siv_app_work;
        const uint8_t *payload = siv_app_work + HEADER;
        size_t count = size - offset;
        if (count > CHUNK) {
            count = CHUNK;
        }
        if (!siv_app_read(siv_app_work, HEADER + CHUNK + TRAILER, timeout)) {
            return "timeout";
        }
        uint32_t seq = siv_container_get32(header + 2);
        size_t len = (size_t)header[6] | (size_t)header[7] << 8;
        /* Fixed wire length lets a frame with corrupt header bytes be
         * rejected and retried without losing the next frame boundary. */
        uint32_t frame_crc = siv_app_crc(0, header, HEADER + CHUNK);
        if (header[0] != 'S' || header[1] != 'V' || frame_crc != siv_container_get32(payload + CHUNK)) {
            siv_app_print("SIV LOAD ACK %lu 1\r\n", (unsigned long)sequence);
        } else if (seq != sequence) {
            siv_app_print("SIV LOAD ACK %lu 2\r\n", (unsigned long)sequence);
        } else if (len != count) {
            siv_app_print("SIV LOAD ACK %lu 1\r\n", (unsigned long)sequence);
        } else if (len) {
            memcpy(siv_app_staged + offset, payload, len);
            crc = siv_app_crc(crc, payload, len);
            offset += len;
            siv_app_print("SIV LOAD ACK %lu 0\r\n", (unsigned long)sequence++);
        } else {
            if (crc != expected_crc) {
                return "crc";
            }
            siv_app_size = size;
            return NULL;
        }
    }
}

static const char *siv_app_command(const char *verb, const char *args)
{
    if (!strcmp(verb, "LOAD")) {
        return siv_app_load(args);
    }
    if (*args) {
        return "arguments";
    }
    if (!strcmp(verb, "INFO")) {
        siv_app_print("SIV DATA version=%s build=%s hsm=%s\r\n", SIV_VERSION, SIV_BUILD_ID,
                      siv_hsm_error() ? siv_hsm_error() : "ready");
        siv_app_print("SIV DATA staged=%p ram=PSRAM bytes=%lu work=%p out=%p ram=DMEM chunk=%u\r\n",
                      (void *)siv_app_staged, (unsigned long)sizeof(siv_app_staged),
                      (void *)siv_app_work, (void *)siv_app_output, SIV_WORK_CHUNK);
        const void *input, *output;
        siv_hsm_addresses(&input, &output);
        siv_app_print("SIV DATA hsm_in=%p hsm_out=%p ram=DMEM\r\n", (void *)input, (void *)output);
        return siv_app_fwu("INFO", NULL);
    }
    if (!strcmp(verb, "VERIFY") || !strcmp(verb, "INSTALL")) {
        siv_container c;
        if (siv_hsm_error()) {
            return siv_hsm_error();
        }
        if (!siv_app_size) {
            return "no_container";
        }
        if (siv_container_parse(&c, siv_app_staged, siv_app_size)) {
            return "container";
        }
        if (!strcmp(verb, "VERIFY")) {
            return siv_install(&c, siv_hsm_backend(), siv_demo_key, siv_app_work, SIV_WORK_CHUNK, NULL, NULL);
        }
        return siv_app_fwu(verb, &c);
    }
    if (!strcmp(verb, "KAT")) {
        return siv_app_kat();
    }
    if (!strcmp(verb, "BENCH")) {
        return siv_app_bench();
    }
    return siv_app_fwu(verb, NULL);
}

static void siv_app_task(void *arg)
{
    (void)arg;
    UART2_Params uart;
    UART2_Params_init(&uart);
    uart.baudRate = 115200;
    uart.readReturnMode = UART2_ReadReturnMode_FULL;
    siv_app_uart = UART2_open(CONFIG_UART_CONSOLE, &uart);
    if (!siv_app_uart) {
        vTaskDelete(NULL);
        return;
    }
    siv_app_print("SIV BOOT version=%s build=%s\r\n", SIV_VERSION, SIV_BUILD_ID);
    const char *hsm_error = siv_hsm_open();
    if (hsm_error) {
        siv_app_print("SIV HSM FAIL reason=%s\r\n", hsm_error);
    } else {
        siv_app_print("SIV HSM OK\r\n");
    }
    char line[96];
    size_t used = 0;
    int invalid = 0;
    for (;;) {
        uint8_t byte;
        if (!siv_app_read(&byte, 1, used || invalid ? pdMS_TO_TICKS(5000) : portMAX_DELAY)) {
            if (used || invalid) {
                siv_app_print("SIV COMMAND FAIL reason=timeout\r\n");
            }
            used = 0;
            invalid = 0;
            continue;
        }
        if (byte == '\r') {
            continue;
        }
        if (byte == '\n') {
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
                int receiving = !strcmp(verb, "LOAD");
                if (!receiving) {
                    UART2_rxDisable(siv_app_uart);
                }
                const char *reason = siv_app_command(verb, args);
                if (!receiving) {
                    UART2_rxEnable(siv_app_uart);
                }
                if (reason) {
                    siv_app_print("SIV %s FAIL reason=%s\r\n", *verb ? verb : "COMMAND", reason);
                } else {
                    siv_app_print("SIV %s OK\r\n", verb);
                }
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
    Board_init();
    if (xTaskCreate(siv_app_task, "siv", 3072, NULL, 1, NULL) == pdPASS) {
        vTaskStartScheduler();
    }
    for (;;) {
    }
}
