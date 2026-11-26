#include "ota_verify.h"

#include "asset_service.h"
#include "bringup.h"
#include "siv_hsm.h"
#include "siv_ota.h"
#include "sys_stats.h"
#include "web.h"
#include "wifi.h"
#include <FreeRTOS.h>
#include <task.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_rtc.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include "lwip/sockets.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *reason;
    uint32_t chunks, bytes, slowest_us, kb_s, cap;
    uint64_t total_us, recv_us, crypto_us;
} ota_result;

static struct {
    siv_ota_stream stream;
    ota_result last;
    uint32_t rate;
    int active, video, hsm_open;
} ota_verify_state __attribute__((section(".internalRAM.bss.ota_verify"), aligned(8)));
/* Absolute linker symbol includes the listener stack, HSM workspace and SDK state. */
extern char ota_dmem_bytes;

static uint32_t ota_verify_now(void)
{
    return HWREG(RTC_BASE + RTC_O_TIME1U);
}

int ota_verify_video_enter(void)
{
    taskENTER_CRITICAL();
    int allowed = !ota_verify_state.active;
    if (allowed) { ota_verify_state.video = 1; }
    taskEXIT_CRITICAL();
    return allowed;
}

void ota_verify_video_leave(void)
{
    taskENTER_CRITICAL();
    ota_verify_state.video = 0;
    taskEXIT_CRITICAL();
}

static void ota_verify_json(char out[OTA_JSON_BYTES], const ota_result *r)
{
    snprintf(out, OTA_JSON_BYTES,
             "{\"ok\":%s,\"reason\":\"%s\",\"chunks\":%" PRIu32 ",\"bytes\":%" PRIu32
             ",\"ms_total\":%" PRIu64 ",\"ms_recv\":%" PRIu64 ",\"ms_crypto\":%" PRIu64
             ",\"slowest_chunk_us\":%" PRIu32 ",\"kb_s\":%" PRIu32 ",\"rate_cap\":%" PRIu32 "}",
             r->reason ? "false" : "true", r->reason ? r->reason : "none", r->chunks, r->bytes,
             r->total_us / 1000u, r->recv_us / 1000u, r->crypto_us / 1000u, r->slowest_us, r->kb_s, r->cap);
}

void ota_verify_reject(char out[OTA_JSON_BYTES], const char *reason, const asset_http_t *request)
{
    taskENTER_CRITICAL();
    uint32_t cap = request && request->has_rate ? request->rate : ota_verify_state.rate;
    taskEXIT_CRITICAL();
    ota_result result = {.reason = reason, .cap = cap};
    ota_verify_json(out, &result);
}

static const char *ota_verify_body(int socket, uint8_t *input, siv_ota_rate *bucket,
                                    uint32_t last_read, uint64_t *recv_us, size_t *count)
{
    uint32_t start = ota_verify_now();
    const char *reason = NULL;
    const siv_ota_stream *s = &ota_verify_state.stream;
    size_t remaining = s->length - s->received;
    size_t want = remaining < SIV_OTA_BURST ? remaining : SIV_OTA_BURST;
    *count = 0;
    for (;;) {
        uint32_t now = ota_verify_now();
        if (!wifi_joined()) { reason = "wifi"; break; }
        if (now - last_read >= 10000000u) { reason = "timeout"; break; }
        uint32_t wait = siv_ota_wait_us(bucket, want, now);
        if (wait) {
            /* Round up through the next complete tick. Recheck RTC credit on wake. */
            vTaskDelay(pdMS_TO_TICKS((wait + 999u) / 1000u) + 1);
            continue;
        }
        int received = lwip_recv(socket, input, want, 0);
        if (received > 0) {
            *count = (size_t)received;
            siv_ota_charge(bucket, *count);
            sys_stats_http((uint32_t)received);
            break;
        }
        if (received == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != ETIMEDOUT)) {
            reason = "disconnect";
            break;
        }
    }
    *recv_us += (uint32_t)(ota_verify_now() - start);
    return reason;
}

int ota_verify_http(int socket, const asset_http_t *request, uint8_t *input,
                    size_t offset, size_t count, char out[OTA_JSON_BYTES])
{
    ota_result result = {0};
    taskENTER_CRITICAL();
    result.cap = request->has_rate ? request->rate : ota_verify_state.rate;
    if (ota_verify_state.active || ota_verify_state.video || asset_service_upload_pending()) {
        result.reason = "busy";
    } else if (!wifi_joined()) {
        result.reason = "wifi";
    } else {
        ota_verify_state.active = 1;
    }
    taskEXIT_CRITICAL();
    if (result.reason) {
        siv_wipe(input, SIV_OTA_BURST);
        ota_verify_json(out, &result);
        return 409;
    }

    siv_ota_stream *s = &ota_verify_state.stream;
    siv_ota_begin(s, request->length);
    uint32_t start = ota_verify_now(), last_read = start, sample = start;
    siv_ota_rate bucket;
    siv_ota_rate_init(&bucket, result.cap, start);
    siv_ota_charge(&bucket, count);
    struct timeval timeout = {0, 100000};
    int code = 422;
    const char *reason = siv_hsm_error();
    if (!reason && !ota_verify_state.hsm_open) {
        reason = siv_hsm_open();
        ota_verify_state.hsm_open = !reason;
    }
    if (reason || lwip_setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout))) {
        reason = reason ? reason : "socket";
        code = 503;
    }
    while (!reason) {
        reason = siv_ota_feed(s, siv_hsm_backend(), input + offset, count, ota_verify_now);
        uint32_t now = ota_verify_now();
        result.total_us += (uint32_t)(now - sample);
        sample = now;
        if (reason || s->received == s->length) { break; }
        offset = 0;
        reason = ota_verify_body(socket, input, &bucket, last_read, &result.recv_us, &count);
        last_read = ota_verify_now();
    }
    if (!reason && lwip_recv(socket, input, 1, MSG_PEEK | MSG_DONTWAIT) > 0) { reason = "size"; }
    result.reason = siv_ota_end(s, reason);
    result.total_us += (uint32_t)(ota_verify_now() - sample);
    result.crypto_us = s->crypto_us;
    result.slowest_us = s->slowest_us;
    result.chunks = s->update.next;
    result.bytes = s->bytes;
    result.kb_s = (uint32_t)(result.total_us ? (uint64_t)result.bytes * 1000u / result.total_us : 0);
    siv_wipe(input, SIV_OTA_BURST);

    taskENTER_CRITICAL();
    ota_verify_state.last = result;
    ota_verify_state.active = 0;
    taskEXIT_CRITICAL();
    ota_verify_json(out, &result);
    char line[OTA_JSON_BYTES + 24];
    snprintf(line, sizeof(line), "OTA DATA verify %s\r\n", out);
    cc35_console_write(line);
    if (!result.reason) { return 200; }
    if (!strcmp(result.reason, "timeout")) { return 408; }
    if (!strcmp(result.reason, "size") || !strcmp(result.reason, "disconnect")) { return 400; }
    return code;
}

int ota_verify_command(const char *line)
{
    if (!strcmp(line, "OTA STATUS")) {
        char json[OTA_JSON_BYTES], out[OTA_JSON_BYTES + 160];
        taskENTER_CRITICAL();
        ota_result last = ota_verify_state.last;
        int active = ota_verify_state.active;
        uint32_t rate = ota_verify_state.rate;
        taskEXIT_CRITICAL();
        ota_verify_json(json, &last);
        snprintf(out, sizeof(out), "OTA STATUS active=%d rate_cap=%" PRIu32 " dmem_bytes=%" PRIuPTR
                 " http_stack_free=%" PRIu32 " listener_stack_free=%" PRIu32 " last=%s\r\n",
                 active, rate, (uintptr_t)&ota_dmem_bytes, web_stack_free(), web_ota_listener_stack_free(),
                 last.total_us || last.reason ? json : "null");
        cc35_console_write(out);
    } else if (!strncmp(line, "OTA RATE ", 9)) {
        uint32_t rate;
        if (!siv_ota_parse_rate(line + 9, &rate)) {
            cc35_console_write("OTA ERROR rate\r\n");
        } else {
            taskENTER_CRITICAL();
            ota_verify_state.rate = rate;
            taskEXIT_CRITICAL();
            char out[48];
            snprintf(out, sizeof(out), "OTA RATE rate_cap=%" PRIu32 "\r\n", rate);
            cc35_console_write(out);
        }
    } else if (!strcmp(line, "OTA") || !strncmp(line, "OTA ", 4)) {
        cc35_console_write("OTA STATUS | OTA RATE <KB/s|0>\r\n");
    } else {
        return 0;
    }
    return 1;
}
