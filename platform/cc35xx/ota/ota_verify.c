#include "ota_verify.h"

#if CC35_LED
#include "led_strip.h"
#endif
#if CC35_OTA_INSTALL
#include "audio_i2s.h"
#include "siv_app.h"
#endif
#if !CC35_OTA_LITE
#include "asset_service.h"
#endif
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
#if CC35_OTA_INSTALL
    uint64_t flash_us;
    uint32_t start_us, write_us, data_kb_s;
    int install;
#endif
#if !CC35_OTA_LITE
    uint32_t stalls;
#endif
} ota_result;

static struct {
    siv_ota_stream stream;
    ota_result last;
    int active, hsm_open;
#if CC35_OTA_INSTALL
    siv_fwu_status slots;
    ota_lite_progress progress;
    uint32_t active_cap, progress_bytes, progress_total;
    int control_busy, last_valid;
#endif
} ota_verify_state __attribute__((section(".internalRAM.bss.ota_verify"), aligned(8)));
static uint32_t ota_rate = 250u;
/* Absolute linker symbol includes the listener stack, HSM workspace and SDK state. */
extern char ota_dmem_bytes;

static uint32_t ota_verify_now(void)
{
    return HWREG(RTC_BASE + RTC_O_TIME1U);
}

#if CC35_LED
static unsigned ota_verify_permille(const siv_ota_stream *s)
{
    /* A 16 MB board can accept a body large enough to overflow received * 1000. */
    return s->length ? (unsigned)((uint64_t)s->received * 1000u / s->length) : 0;
}
#endif

#if CC35_BENCH_TRACE && !CC35_OTA_LITE
static void ota_verify_trace(int end, uint32_t value)
{
    sys_timeline_event(end ? SYS_TIMELINE_VERIFY_END : SYS_TIMELINE_VERIFY_START, value);
}
#endif

#if CC35_OTA_INSTALL
uint32_t siv_app_time_us(void) { return ota_verify_now(); }
void siv_app_rebooting(void) { cc35_cache_flush(); }

static void ota_verify_phase(const char *phase)
{
    taskENTER_CRITICAL();
    ota_verify_state.progress.phase = phase;
    taskEXIT_CRITICAL();
}

int siv_app_flash_pause(void)
{
    ota_verify_phase("erasing");
#if CC35_LED
    led_strip_ota(LED_STRIP_OTA_ERASING, 0);
#endif
#if !CC35_ERASE_AUDIO
    int error = audio_i2s_pause_for_flash();
    if (error) { return error; }
#endif
#if !CC35_OTA_LITE
    sys_stats_erase_begin();
#endif
    return 0;
}

void siv_app_flash_resume(void)
{
#if !CC35_OTA_LITE
    sys_stats_erase_end();
#endif
#if !CC35_ERASE_AUDIO
    audio_i2s_resume_after_flash();
#endif
    ota_verify_phase("writing");
}

static const char *ota_verify_peer_error(void *peer)
{
    int socket = *(int *)peer;
    uint8_t byte;
    if (!wifi_joined()) { return "wifi"; }
    int received = lwip_recv(socket, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    if (received == 0 || (received < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        return "disconnect";
    }
    return NULL;
}

void ota_verify_boot(void)
{
    siv_app_slots(&ota_verify_state.slots);
    ota_verify_state.progress.phase = ota_verify_state.slots.trial ? "trial" : "idle";
    if (ota_verify_state.slots.trial) {
        cc35_console_write("OTA TRIAL version=" CC35_IMAGE_VERSION "\r\n");
    }
#if CC35_LED
    else { led_strip_ota(LED_STRIP_OTA_IDLE, 0); }
#endif
}

void ota_verify_progress(ota_lite_progress *progress)
{
    taskENTER_CRITICAL();
    *progress = ota_verify_state.progress;
    taskEXIT_CRITICAL();
}

static siv_ota_state ota_verify_mode(void)
{
    if (ota_verify_state.active || ota_verify_state.control_busy) { return OTA_TRANSFER; }
    if (ota_verify_state.slots.pending) {
        return ota_verify_state.slots.trial ? OTA_PENDING : OTA_STAGED;
    }
    return ota_verify_state.slots.trial ? OTA_TRIAL : OTA_IDLE;
}
#endif

static void ota_verify_json(char out[OTA_JSON_BYTES], const ota_result *r)
{
    snprintf(out, OTA_JSON_BYTES,
             "{\"ok\":%s,\"reason\":\"%s\",\"chunks\":%" PRIu32 ",\"bytes\":%" PRIu32
             ",\"ms_total\":%" PRIu64 ",\"ms_recv\":%" PRIu64 ",\"ms_crypto\":%" PRIu64
             ",\"slowest_chunk_us\":%" PRIu32 ",\"kb_s\":%" PRIu32 ",\"rate_cap\":%" PRIu32
#if CC35_OTA_INSTALL
             ",\"mode\":\"%s\",\"staged\":%s,\"ms_start\":%" PRIu32 ",\"ms_fwu\":%" PRIu64
             ",\"max_write_us\":%" PRIu32 ",\"data_kb_s\":%" PRIu32
#endif
#if !CC35_OTA_LITE
             ",\"stalls\":%" PRIu32
#endif
             "}",
             r->reason ? "false" : "true", r->reason ? r->reason : "none", r->chunks, r->bytes,
             r->total_us / 1000u, r->recv_us / 1000u, r->crypto_us / 1000u, r->slowest_us, r->kb_s, r->cap
#if CC35_OTA_INSTALL
             , r->install ? "install" : "verify", r->install && !r->reason ? "true" : "false",
             r->start_us / 1000u, r->flash_us / 1000u,
             r->write_us, r->data_kb_s
#endif
#if !CC35_OTA_LITE
             , r->stalls
#endif
             );
}

void ota_verify_reject(char out[OTA_JSON_BYTES], const char *reason, const asset_http_t *request)
{
#if CC35_LED
    led_strip_ota(LED_STRIP_OTA_FAILED, 0);
#endif
    taskENTER_CRITICAL();
    uint32_t cap = request && request->has_rate ? request->rate : ota_rate;
    taskEXIT_CRITICAL();
    ota_result result = {.reason = reason, .cap = cap};
#if CC35_OTA_INSTALL
    result.install = request && request->route == ASSET_HTTP_OTA_INSTALL;
#endif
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
#if CC35_OTA_INSTALL
    siv_fwu_target target = {.peer_error = ota_verify_peer_error, .peer = &socket};
    siv_fwu fwu = siv_app_updater(&target);
    result.install = request->route == ASSET_HTTP_OTA_INSTALL;
#endif
    taskENTER_CRITICAL();
    result.cap = request->has_rate ? request->rate : ota_rate;
#if CC35_OTA_INSTALL
    result.reason = siv_ota_route_guard(result.install ? OTA_ROUTE_INSTALL : OTA_ROUTE_VERIFY,
                                       ota_verify_mode());
    if (!result.reason && !wifi_joined()) { result.reason = "wifi"; }
#if !CC35_OTA_LITE
    /* The product's pack writer is a second flash/PSRAM client: never run both. */
    if (!result.reason && asset_service_upload_pending()) { result.reason = "busy"; }
#endif
    if (!result.reason && result.install && !ota_verify_state.slots.running) { result.reason = "slot_query"; }
    if (!result.reason) {
        if (result.install) { siv_app_destination(&target, &ota_verify_state.slots); }
        ota_verify_state.active = 1;
        ota_verify_state.active_cap = result.cap;
        ota_verify_state.progress_bytes = ota_verify_state.progress_total = 0;
        ota_verify_state.progress = (ota_lite_progress){.phase = "verifying"};
    }
#else
    result.reason = siv_ota_verify_guard(ota_verify_state.active, asset_service_upload_pending(), wifi_joined());
    if (!result.reason) { ota_verify_state.active = 1; }
#endif
    taskEXIT_CRITICAL();
    if (result.reason) {
#if CC35_LED
        led_strip_ota(LED_STRIP_OTA_FAILED, 0);
#endif
        siv_wipe(input, SIV_OTA_BURST);
        ota_verify_json(out, &result);
        return 409;
    }

    siv_ota_stream *s = &ota_verify_state.stream;
    siv_ota_begin(s, request->length);
#if CC35_OTA_INSTALL
    s->fwu = result.install ? &fwu : NULL;
#endif
#if CC35_BENCH_TRACE && !CC35_OTA_LITE
    s->observe_chunk = ota_verify_trace;
#endif
    uint32_t start = ota_verify_now(), last_read = start, sample = start;
#if CC35_LED
    uint32_t led_last_us = start;
    led_strip_ota_phase_t led_phase = LED_STRIP_OTA_IDLE;
    if (request->route == ASSET_HTTP_OTA_VERIFY) {
        led_phase = LED_STRIP_OTA_VERIFYING;
        led_strip_ota(led_phase, 0);
    }
#endif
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
#if CC35_LED
        /* Flash resume also runs for standalone erase and failure cleanup.
         * Only a successful first install chunk starts the green fill. */
        if (!reason && (led_phase == LED_STRIP_OTA_IDLE ? s->update.next != 0 :
                        now - led_last_us >= 250000u)) {
            if (led_phase == LED_STRIP_OTA_IDLE) { led_phase = LED_STRIP_OTA_WRITING; }
            led_strip_ota(led_phase, ota_verify_permille(s));
            led_last_us = now;
        }
#endif
#if CC35_OTA_INSTALL
        uint32_t total = s->update.container.plaintext_len;
        uint32_t percent = total ? (uint32_t)((uint64_t)s->bytes * 100u / total) : 0;
        uint32_t kb_s = (uint32_t)(result.total_us > target.start_us ?
            (uint64_t)s->bytes * 1000u / (result.total_us - target.start_us) : 0);
        taskENTER_CRITICAL();
        if (result.install && s->update.next) {
            unsigned inactive = ota_verify_state.slots.running == 1 ? 1 : 0;
            ota_verify_state.slots.slot[inactive].state = "WRITING";
            ota_verify_state.slots.slot[inactive].version = s->update.container.version;
        }
        ota_verify_state.progress_bytes = s->bytes;
        ota_verify_state.progress_total = total;
        ota_verify_state.progress.percent = percent;
        ota_verify_state.progress.kb_s = kb_s;
        taskEXIT_CRITICAL();
        /* Local flash work is excluded from the peer idle window. */
        last_read = now;
#endif
        if (reason || s->received == s->length) { break; }
        offset = 0;
        reason = ota_verify_body(socket, input, &bucket, last_read, &result.recv_us, &count);
        last_read = ota_verify_now();
    }
    if (!reason && lwip_recv(socket, input, 1, MSG_PEEK | MSG_DONTWAIT) > 0) { reason = "size"; }
#if CC35_OTA_INSTALL
    uint64_t chunk_fwu_us = target.flash_us;
    if (result.install && !reason) { reason = ota_verify_peer_error(&socket); }
#endif
    result.reason = siv_ota_end(s, reason);
    result.total_us += (uint32_t)(ota_verify_now() - sample);
    result.crypto_us = s->crypto_us;
    result.slowest_us = s->slowest_us;
    result.chunks = s->update.next;
    result.bytes = s->bytes;
    result.kb_s = (uint32_t)(result.total_us ? (uint64_t)result.bytes * 1000u / result.total_us : 0);
#if CC35_OTA_INSTALL
    if (target.transport_error && result.reason && !strcmp(result.reason, "start")) {
        result.reason = target.transport_error;
    }
    result.crypto_us = result.crypto_us > chunk_fwu_us ? result.crypto_us - chunk_fwu_us : 0;
    result.start_us = target.start_us;
    result.flash_us = target.flash_us;
    result.write_us = target.slowest_write_us;
    result.data_kb_s = (uint32_t)(result.total_us > result.start_us ?
        (uint64_t)result.bytes * 1000u / (result.total_us - result.start_us) : 0);
    siv_fwu_status slots;
    if (result.install) { siv_app_slots(&slots); }
#endif
#if !CC35_OTA_LITE
    result.stalls = s->stalls;
#endif
    siv_wipe(input, SIV_OTA_BURST);

    taskENTER_CRITICAL();
    ota_verify_state.last = result;
#if CC35_OTA_INSTALL
    ota_verify_state.last_valid = 1;
    if (result.install) { ota_verify_state.slots = slots; }
    ota_verify_state.progress.reason = result.reason;
    ota_verify_state.progress.kb_s = result.data_kb_s;
    ota_verify_state.progress.phase = result.reason ? "failed" : result.install ? "staged" :
                                      ota_verify_state.slots.trial ? "trial" : "idle";
#endif
    ota_verify_state.active = 0;
    taskEXIT_CRITICAL();
#if CC35_LED
    led_strip_ota(result.reason ? LED_STRIP_OTA_FAILED : LED_STRIP_OTA_PASSED, ota_verify_permille(s));
    if (request->route == ASSET_HTTP_OTA_VERIFY) { led_strip_ota(LED_STRIP_OTA_IDLE, 0); }
#endif
    ota_verify_json(out, &result);
    char line[OTA_JSON_BYTES + 24];
#if CC35_OTA_INSTALL
    snprintf(line, sizeof(line), "OTA DATA %s %s\r\n", result.install ? "install" : "verify", out);
#else
    /* verify-only product image (no FWU adapter) */
    snprintf(line, sizeof(line), "OTA DATA verify %s\r\n", out);
#endif
    cc35_console_write(line);
    if (!result.reason) { return 200; }
    if (!strcmp(result.reason, "timeout")) { return 408; }
    if (!strcmp(result.reason, "size") || !strcmp(result.reason, "disconnect")) { return 400; }
    return code;
}

#if CC35_OTA_INSTALL
void ota_verify_status(char out[OTA_STATUS_BYTES])
{
    char last_json[OTA_JSON_BYTES], slot_json[2][128];
    taskENTER_CRITICAL();
    siv_fwu_status slots = ota_verify_state.slots;
    ota_lite_progress progress = ota_verify_state.progress;
    ota_result last = ota_verify_state.last;
    uint32_t cap = ota_rate, active_cap = ota_verify_state.active_cap;
    uint32_t bytes = ota_verify_state.progress_bytes, total = ota_verify_state.progress_total;
    int active = ota_verify_state.active, busy = ota_verify_state.control_busy, valid = ota_verify_state.last_valid;
    taskEXIT_CRITICAL();

    for (unsigned i = 0; i < 2; ++i) {
        siv_version v = slots.slot[i].version;
        snprintf(slot_json[i], sizeof(slot_json[i]),
                 "{\"slot\":%u,\"state\":\"%s\",\"version\":\"%u.%u.%u.%" PRIu32 "\",\"primary\":%s,\"running\":%s}",
                 i + 1, slots.slot[i].state ? slots.slot[i].state : "UNKNOWN",
                 (unsigned)v.major, (unsigned)v.minor, (unsigned)v.revision, v.build,
                 slots.slot[i].primary ? "true" : "false", slots.slot[i].running ? "true" : "false");
    }
    if (valid) { ota_verify_json(last_json, &last); }
    const char *accept = active || busy ? "busy" : slots.accept_reason;
    snprintf(out, OTA_STATUS_BYTES,
             "{\"ok\":true,\"slots\":[%s,%s],\"running_slot\":%u,\"trial\":%s,\"accept\":%s,"
             "\"accept_reason\":\"%s\",\"reboot_pending\":%s,\"active\":%s,\"rate_cap\":%" PRIu32
             ",\"active_rate_cap\":%" PRIu32 ",\"state\":\"%s\",\"progress_bytes\":%" PRIu32
             ",\"progress_total\":%" PRIu32 ",\"percent\":%" PRIu32 ",\"data_kb_s\":%" PRIu32
             ",\"http_stack_free\":%" PRIu32 ",\"listener_stack_free\":%" PRIu32 ",\"last\":%s}",
             slot_json[0], slot_json[1], slots.running, slots.trial ? "true" : "false", accept ? "false" : "true",
             accept ? accept : "ready", slots.pending ? "true" : "false", active ? "true" : "false",
             cap, active ? active_cap : 0, progress.phase, bytes, total, progress.percent, progress.kb_s,
             web_stack_free(), web_ota_listener_stack_free(), valid ? last_json : "null");
}

int ota_verify_control(siv_ota_route route, char out[OTA_JSON_BYTES])
{
    taskENTER_CRITICAL();
    const char *reason = siv_ota_route_guard(route, ota_verify_mode());
    if (!reason) { ota_verify_state.control_busy = 1; }
    taskEXIT_CRITICAL();
    if (reason) {
        ota_verify_reject(out, reason, NULL);
        return 409;
    }
    if (route == OTA_ROUTE_REBOOT) {
        strcpy(out, "{\"ok\":true,\"reboot\":true}");
        return 202;
    }
    reason = siv_app_fwu(route == OTA_ROUTE_ACCEPT ? "ACCEPT" : "REJECT");
    siv_fwu_status status;
    siv_app_slots(&status);
    taskENTER_CRITICAL();
    ota_verify_state.slots = status;
    if (!reason) {
        ota_verify_state.progress = (ota_lite_progress){
            .phase = route == OTA_ROUTE_ACCEPT ? "accepted" : "rejected"
        };
    }
    ota_verify_state.control_busy = 0;
    taskEXIT_CRITICAL();
    if (reason) {
        ota_verify_reject(out, reason, NULL);
        return 409;
    }
#if CC35_LED
    if (route == OTA_ROUTE_REJECT) { led_strip_ota(LED_STRIP_OTA_FAILED, 0); }
#endif
    strcpy(out, "{\"ok\":true,\"reboot_pending\":true}");
    return 200;
}

#if !CC35_OTA_LITE
int ota_verify_erase(char out[OTA_JSON_BYTES])
{
    siv_fwu_status slots;
    taskENTER_CRITICAL();
    const char *reason = siv_ota_route_guard(OTA_ROUTE_ERASE, ota_verify_mode());
    slots = ota_verify_state.slots;
    if (!reason && !slots.running) { reason = "slot_query"; }
    /* The pack writer is a second flash/PSRAM client, as for install: never run both. */
    if (!reason && asset_service_upload_pending()) { reason = "busy"; }
    if (!reason) { ota_verify_state.control_busy = 1; }
    taskEXIT_CRITICAL();
    if (reason) {
        ota_verify_reject(out, reason, NULL);
        return 409;
    }
    siv_fwu_target target = {0};
    siv_app_destination(&target, &slots);
    /* Pauses audio and masks interrupts per sector, so the picture holds for the erase (chip-limits #14). */
    reason = siv_app_erase_inactive(&target);
    siv_app_slots(&slots);
    taskENTER_CRITICAL();
    ota_verify_state.slots = slots;
    ota_verify_state.progress = (ota_lite_progress){.phase = reason ? "failed" : "erased", .reason = reason};
    ota_verify_state.control_busy = 0;
    taskEXIT_CRITICAL();
    if (reason) {
        ota_verify_reject(out, reason, NULL);
        return 500;
    }
#if CC35_LED
    led_strip_ota(LED_STRIP_OTA_IDLE, 0);
#endif
    snprintf(out, OTA_JSON_BYTES, "{\"ok\":true,\"erased\":true,\"ms_erase\":%" PRIu32 "}", target.start_us / 1000u);
    char line[OTA_JSON_BYTES + 24];
    snprintf(line, sizeof(line), "OTA DATA erase %s\r\n", out);
    cc35_console_write(line);
    return 200;
}
#endif

void ota_verify_reboot(void)
{
    /* Allow the queued HTTP response and FIN, or UART response, to leave. */
    cc35_delay_ms(250);
    const char *reason = siv_app_fwu("REBOOT");
    taskENTER_CRITICAL();
    ota_verify_state.control_busy = 0;
    taskEXIT_CRITICAL();
    char out[64];
    snprintf(out, sizeof(out), "OTA REBOOT ERROR %s\r\n", reason ? reason : "reset");
    cc35_console_write(out);
}
#endif

int ota_verify_command(const char *line)
{
    if (!strcmp(line, "OTA STATUS")) {
#if CC35_OTA_INSTALL
#if CC35_OTA_LITE
        char out[OTA_STATUS_BYTES + 16] = "OTA STATUS ";
#else
        /* The product's console task keeps a 4 KiB stack: the 1.1 KB reply lives in .bss. */
        static char out[OTA_STATUS_BYTES + 16];
        strcpy(out, "OTA STATUS ");
#endif
        ota_verify_status(out + 11);
        strcat(out, "\r\n");
        cc35_console_write(out);
#else
        char json[OTA_JSON_BYTES], out[OTA_JSON_BYTES + 160];
        taskENTER_CRITICAL();
        ota_result last = ota_verify_state.last;
        int active = ota_verify_state.active;
        uint32_t rate = ota_rate;
        taskEXIT_CRITICAL();
        ota_verify_json(json, &last);
        snprintf(out, sizeof(out), "OTA STATUS active=%d rate_cap=%" PRIu32 " dmem_bytes=%" PRIuPTR
                 " http_stack_free=%" PRIu32 " listener_stack_free=%" PRIu32 " last=%s\r\n",
                 active, rate, (uintptr_t)&ota_dmem_bytes, web_stack_free(), web_ota_listener_stack_free(),
                 last.total_us || last.reason ? json : "null");
        cc35_console_write(out);
#endif
#if CC35_OTA_INSTALL
    } else if (!strcmp(line, "OTA ACCEPT") || !strcmp(line, "OTA REJECT") || !strcmp(line, "OTA REBOOT")) {
        siv_ota_route route = !strcmp(line, "OTA ACCEPT") ? OTA_ROUTE_ACCEPT :
                              !strcmp(line, "OTA REJECT") ? OTA_ROUTE_REJECT : OTA_ROUTE_REBOOT;
        char out[OTA_JSON_BYTES + 16];
        int code = ota_verify_control(route, out);
        strcat(out, "\r\n");
        cc35_console_write(out);
        if (code == 202) { ota_verify_reboot(); }
#endif
    } else if (!strcmp(line, "OTA RATE")) {
        taskENTER_CRITICAL();
        uint32_t rate = ota_rate;
        taskEXIT_CRITICAL();
        char out[48];
        snprintf(out, sizeof(out), "OTA RATE rate_cap=%" PRIu32 "\r\n", rate);
        cc35_console_write(out);
    } else if (!strncmp(line, "OTA RATE ", 9)) {
        uint32_t rate;
        if (!siv_ota_parse_rate(line + 9, &rate)) {
            cc35_console_write("OTA ERROR rate\r\n");
        } else {
            taskENTER_CRITICAL();
            ota_rate = rate;
            taskEXIT_CRITICAL();
            char out[48];
            snprintf(out, sizeof(out), "OTA RATE rate_cap=%" PRIu32 "\r\n", rate);
            cc35_console_write(out);
        }
    } else if (!strcmp(line, "OTA") || !strncmp(line, "OTA ", 4)) {
#if CC35_OTA_INSTALL
        cc35_console_write("OTA STATUS | OTA ACCEPT | OTA REJECT | OTA REBOOT | OTA RATE <KB/s|0>\r\n");
#else
        cc35_console_write("OTA STATUS | OTA RATE <KB/s|0>\r\n");
#endif
    } else {
        return 0;
    }
    return 1;
}
