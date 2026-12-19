/* Adapted from doom_cc35/web.c's bounded, close-after-response server.
 * The socket adapter runs outside tcpip: queued console handoffs may wait
 * without blocking the lwIP core or the SDK event/transport tasks. */
#include "web.h"
#include "wifi.h"
#if !CC35_OTA_LITE
#include "asset_service.h"
#include "asset_http.h"
#include "asset_runtime.h"
#endif
#include "bringup.h"
#include "sys_stats.h"
#include <FreeRTOS.h>
#include <task.h>
#include "lwip/sockets.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#if CC35_SIV_OTA
#include "ota_verify.h"
#include <stdatomic.h>
#endif

#if CC35_OTA_LITE && CC35_SIV_OTA
static char web_response[OTA_STATUS_BYTES];
#elif CC35_OTA_LITE
static char web_response[640];
#else
static char web_response[ASSET_SERVICE_JSON + 1024U];
#endif
#if CC35_OTA_INSTALL
/* Status reader for the acceptor while the worker owns the server. */
static char web_status_response[OTA_STATUS_BYTES];
static uint8_t web_status_input[256];
static asset_http_t web_status_request;
#endif
#if defined(_MSC_VER)
static uint8_t web_input[1460];
#else
static uint8_t web_input[1460] __attribute__((section(".internalRAM.bss.web"), aligned(32)));
#endif
#if !CC35_OTA_LITE
static char web_last[256] = "null";
#endif
static TaskHandle_t web_worker;
#if CC35_SIV_OTA
#define WEB_OTA_RAM __attribute__((section(".internalRAM.bss.ota_http"), aligned(8)))
static TaskHandle_t web_acceptor WEB_OTA_RAM;
static _Atomic int web_busy WEB_OTA_RAM;
#if CC35_OTA_INSTALL && !CC35_OTA_LITE
/* The product's busy path also formats /ota/status here; one more KiB than the board-proven lite stack. */
#define WEB_ACCEPTOR_STACK_BYTES 4096
#else
#define WEB_ACCEPTOR_STACK_BYTES 3072
#endif
static StackType_t web_acceptor_stack[WEB_ACCEPTOR_STACK_BYTES / sizeof(StackType_t)]
    WEB_OTA_RAM;
static StaticTask_t web_acceptor_tcb WEB_OTA_RAM;
#endif
static uint32_t web_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
static int web_write(int socket, const void *data, size_t size)
{
    const char *bytes = data;
    uint32_t last = web_ms();
    while (size) {
        size_t count = size > 1024 ? 1024 : size;
        int sent = lwip_send(socket, bytes, count, MSG_DONTWAIT);
        if (sent < 0 && (errno == EWOULDBLOCK || errno == EAGAIN) && web_ms() - last < 5000) {
            cc35_delay_ms(1); continue;
        }
        if (sent <= 0) { return 0; }
        last = web_ms(); bytes += sent; size -= (size_t)sent;
    }
    return 1;
}
static void web_reply(int socket, int code, const char *json)
{
    char header[192];
    int n = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        code, code == 200 ? "OK" : code == 202 ? "Accepted" : "Error", (unsigned)strlen(json));
    if (n > 0 && (size_t)n < sizeof(header) && web_write(socket, header, (size_t)n)) {
        (void)web_write(socket, json, strlen(json));
    }
}
static void web_error(int socket, int code, const char *reason)
{
    char json[192];
    snprintf(json, sizeof(json), "{\"ok\":false,\"reason\":\"%s\"}", reason); web_reply(socket, code, json);
}
#if CC35_OTA_INSTALL
#if !CC35_OTA_LITE
/* GET /ota/status and POST /ota/accept|reject|reboot for the 16 MB product. Same replies as the lite
 * switch below, which is left untouched so the lite image stays byte-identical. */
static void web_ota_control(int socket, const asset_http_t *request, char response[OTA_STATUS_BYTES])
{
    if (request->route == ASSET_HTTP_OTA_STATUS) {
        ota_verify_status(response);
        web_reply(socket, 200, response);
        return;
    }
    if (request->route == ASSET_HTTP_OTA_ERASE) {
        /* Replies only after the erase returns: the PC's request waits (120 s timeout in siv_push.py). */
        int code = ota_verify_erase(response);
        web_reply(socket, code, response);
        return;
    }
    siv_ota_route route = request->route == ASSET_HTTP_OTA_ACCEPT ? OTA_ROUTE_ACCEPT :
                          request->route == ASSET_HTTP_OTA_REJECT ? OTA_ROUTE_REJECT : OTA_ROUTE_REBOOT;
    int code = ota_verify_control(route, response);
    web_reply(socket, code, response);
    if (code == 202) {
        (void)lwip_shutdown(socket, SHUT_WR);
        ota_verify_reboot();
    }
}
#endif

static void web_ota_request(int socket, asset_http_t *request, uint8_t *input, size_t capacity,
                            char response[OTA_STATUS_BYTES], int busy)
{
    asset_http_init(request);
    uint32_t start = web_ms(), limit = busy ? 250 : 10000;
    while (web_ms() - start < limit) {
        int count = lwip_recv(socket, input, capacity, 0);
        if (count <= 0) { break; }
        size_t consumed;
        int code = asset_http_headers(request, input, (size_t)count, &consumed, 0);
        if (code) {
            if (request->route == ASSET_HTTP_OTA_VERIFY || request->route == ASSET_HTTP_OTA_INSTALL) {
                ota_verify_reject(response, code == 413 ? "size" : code == 411 ? "length" : "request", request);
                web_reply(socket, code, response);
#if !CC35_OTA_LITE
            } else if (busy) {
                /* The product's pack routes need a body capacity this reader doesn't have: keep
                 * answering "busy" while the worker owns the server, as before O1c. */
                ota_verify_reject(response, "busy", NULL);
                web_reply(socket, 409, response);
#endif
            } else {
                web_error(socket, code, "request");
            }
            return;
        }
        if (!request->ready) { continue; }
        if (busy && request->route != ASSET_HTTP_OTA_STATUS) { break; }
        if (request->route == ASSET_HTTP_OTA_VERIFY || request->route == ASSET_HTTP_OTA_INSTALL) {
            code = ota_verify_http(socket, request, input, consumed, (size_t)count - consumed, response);
            web_reply(socket, code, response);
            return;
        }
        if (consumed != (size_t)count) { web_error(socket, 400, "unexpected body"); return; }
#if !CC35_OTA_LITE
        web_ota_control(socket, request, response);
        return;
#else
        switch (request->route) {
        case ASSET_HTTP_OTA_STATUS:
            ota_verify_status(response);
            web_reply(socket, 200, response);
            return;
        case ASSET_HTTP_STATUS: {
            static const char prefix[] = "{\"version\":\"" CC35_IMAGE_VERSION "\",\"wifi\":";
            memcpy(response, prefix, sizeof(prefix) - 1);
            size_t n = wifi_json(response + sizeof(prefix) - 1, OTA_STATUS_BYTES - sizeof(prefix));
            if (!n) { web_error(socket, 500, "wifi snapshot"); return; }
            memcpy(response + sizeof(prefix) - 1 + n, "}", 2);
            web_reply(socket, 200, response);
            return;
        }
        default: {
            siv_ota_route route = request->route == ASSET_HTTP_OTA_ACCEPT ? OTA_ROUTE_ACCEPT :
                                  request->route == ASSET_HTTP_OTA_REJECT ? OTA_ROUTE_REJECT : OTA_ROUTE_REBOOT;
            code = ota_verify_control(route, response);
            web_reply(socket, code, response);
            if (code == 202) {
                (void)lwip_shutdown(socket, SHUT_WR);
                ota_verify_reboot();
            }
            return;
        }
        }
#endif
    }
    if (busy) {
        ota_verify_reject(response, "busy", NULL);
        web_reply(socket, 409, response);
    } else {
        web_error(socket, 400, "incomplete request headers");
    }
}
#endif

#if CC35_OTA_LITE
#if CC35_SIV_OTA
static void web_client(int socket)
{
    asset_http_t request;
    web_ota_request(socket, &request, web_input, sizeof(web_input), web_response, 0);
}
#else
static void web_client(int socket)
{
    static const char request_10[] = "GET /status HTTP/1.0\r\n";
    static const char request_11[] = "GET /status HTTP/1.1\r\n";
    size_t used = 0;
    uint32_t start = web_ms();
    while (used < sizeof(web_input) - 1 && web_ms() - start < 10000) {
        int count = lwip_recv(socket, web_input + used, sizeof(web_input) - used - 1, 0);
        if (count <= 0) { break; }
        used += (size_t)count;
        web_input[used] = '\0';
        char *end = strstr((char *)web_input, "\r\n\r\n");
        if (!end) { continue; }
        if (end + 4 != (char *)web_input + used ||
            (strncmp((char *)web_input, request_10, sizeof(request_10) - 1) &&
             strncmp((char *)web_input, request_11, sizeof(request_11) - 1))) {
            web_error(socket, 400, "expected GET /status"); return;
        }
        static const char prefix[] = "{\"version\":\"" CC35_IMAGE_VERSION "\",\"wifi\":";
        memcpy(web_response, prefix, sizeof(prefix) - 1);
        size_t n = wifi_json(web_response + sizeof(prefix) - 1, sizeof(web_response) - sizeof(prefix));
        if (!n) { web_error(socket, 500, "wifi snapshot"); return; }
        memcpy(web_response + sizeof(prefix) - 1 + n, "}", 2);
        web_reply(socket, 200, web_response);
        return;
    }
    web_error(socket, 400, "incomplete request headers");
}
#endif
#else
static void web_status(int socket)
{
    size_t used = 0, n;
    memcpy(web_response, "{\"wifi\":", 8); used = 8;
    n = wifi_json(web_response + used, sizeof(web_response) - used);
    if (!n) { web_error(socket, 500, "wifi snapshot"); return; } used += n;
    memcpy(web_response + used, ",\"pack\":", 8); used += 8;
    n = asset_service_json(web_response + used, sizeof(web_response) - used);
    if (!n) { web_error(socket, 500, "pack snapshot"); return; } used += n;
    snprintf(web_response + used, sizeof(web_response) - used, ",\"uploading\":%s,\"last_upload\":%s}",
        asset_service_upload_pending() ? "true" : "false", web_last);
    web_reply(socket, 200, web_response);
}
static void web_client(int socket)
{
    /* The manifest CRCs reuse the header buffer's stack space. Only /pack
     * switches to the upload member, once all headers are consumed. */
    union { asset_http_t request; asset_service_upload_t upload; } state;
    asset_http_cursor_t *cursor = &state.upload.cursor;
    asset_http_init(&state.request);
    uint32_t start = web_ms();
    int active = 0, failed = 0;
    for (;;) {
        int count = lwip_recv(socket, web_input, sizeof(web_input), 0);
        if (count <= 0) { failed = 1; break; }
        sys_stats_http((uint32_t)count);
        size_t consumed = 0;
        if (!active) {
            asset_http_t *request = &state.request;
            int error = asset_http_headers(request, web_input, (size_t)count, &consumed, ASSET_PSRAM_CAPACITY);
            if (error) {
#if CC35_SIV_OTA
                if (request->route == ASSET_HTTP_OTA_VERIFY
#if CC35_OTA_INSTALL
                    || request->route == ASSET_HTTP_OTA_INSTALL
#endif
                    ) {
                    ota_verify_reject(web_response, error == 413 ? "size" : error == 411 ? "length" : "request", request);
                    web_reply(socket, error, web_response);
                    return;
                }
#endif
                web_error(socket, error, error == 413 ? "pack exceeds PSRAM capacity" :
                    error == 411 ? "Content-Length required" : "invalid request headers/path/query"); return;
            }
            if (!request->ready) {
                if (web_ms() - start > 10000) { web_error(socket, 408, "header timeout"); return; }
                continue;
            }
#if CC35_SIV_OTA
            if (request->route == ASSET_HTTP_OTA_VERIFY
#if CC35_OTA_INSTALL
                || request->route == ASSET_HTTP_OTA_INSTALL
#endif
                ) {
                int code = ota_verify_http(socket, request, web_input, consumed, (size_t)count - consumed, web_response);
                web_reply(socket, code, web_response);
                return;
            }
#if CC35_OTA_INSTALL
            if (request->route == ASSET_HTTP_OTA_STATUS || request->route == ASSET_HTTP_OTA_ACCEPT ||
                request->route == ASSET_HTTP_OTA_REJECT || request->route == ASSET_HTTP_OTA_REBOOT ||
                request->route == ASSET_HTTP_OTA_ERASE) {
                if (consumed != (size_t)count) { web_error(socket, 400, "unexpected body"); return; }
                web_ota_control(socket, request, web_response);
                return;
            }
#endif
#endif
            if (request->route != ASSET_HTTP_PACK) {
                if (consumed != (size_t)count) { web_error(socket, 400, "unexpected body"); return; }
                if (request->route == ASSET_HTTP_STATUS) { web_status(socket); }
#if CC35_PLAY_STOP
                else if (request->route == ASSET_HTTP_STOP) {
                    web_reply(socket, 200, asset_service_stop() ? "{\"ok\":true,\"playing\":1}" :
                                                                  "{\"ok\":true,\"playing\":0}");
                }
#endif
                else if (request->route == ASSET_HTTP_SAVE) {
                    const char *reason;
                    int code = asset_service_save(&reason);
                    if (code == 202) { web_reply(socket, code, "{\"ok\":true,\"reset\":true}"); }
                    else { web_error(socket, code, reason); }
                }
                else {
                    int code = asset_service_play(request->id, request->loops);
                    if (code == 202) { web_reply(socket, code, "{\"ok\":true,\"queued\":true}"); }
                    else { web_error(socket, code, code == 404 ? "VIDEO/ANIM id unavailable" : "player busy"); }
                }
                return;
            }
            void *destination = asset_service_begin();
            if (!destination) { web_error(socket, 503, "display unavailable"); return; }
            active = 1; start = web_ms();
            uint32_t length = request->length;
            if (asset_http_begin(cursor, destination, ASSET_PSRAM_CAPACITY, length)) { failed = 1; break; }
            cursor->now_us = sys_stats_now_us;
        }
        if (asset_http_write(cursor, web_input + consumed, (size_t)count - consumed)) { failed = 1; break; }
        if (cursor->received == cursor->size) { break; }
        /* Inactivity is bounded by SO_RCVTIMEO; total duration also bounded
         * against a peer that sends a byte just before each inactivity limit. */
        if (web_ms() - start > 300000) { failed = 1; break; }
    }
    if (!active) { web_error(socket, 400, "short request"); return; }
    asset_service_finish(&state.upload, failed);
    uint32_t ms = web_ms() - start;
    if (!ms) { ms = 1; }
    char timing[64];
    unsigned long finish_us = state.upload.finish_us, crc_us = cursor->crc_us;
    snprintf(timing, sizeof(timing), "\"finish_ms\":%lu.%03lu,\"crc_ms\":%lu.%03lu",
        finish_us / 1000, finish_us % 1000, crc_us / 1000, crc_us % 1000);
    if (failed || state.upload.result) {
        snprintf(web_last, sizeof(web_last), "{\"ok\":false,\"bytes\":%lu,\"reason\":\"%s\",%s}",
            (unsigned long)cursor->received, failed ? "short/oversized body or timeout" :
            asset_error_string(state.upload.result), timing);
        web_reply(socket, failed ? 400 : 422, web_last);
    } else {
        snprintf(web_last, sizeof(web_last), "{\"ok\":true,\"bytes\":%lu,\"crc32\":\"%08lx\",\"entries\":%lu,\"kb_s\":%lu,%s}",
            (unsigned long)cursor->received, (unsigned long)cursor->crcs.whole, (unsigned long)state.upload.entries,
            (unsigned long)((uint64_t)cursor->received / ms), timing);
        web_reply(socket, 200, web_last);
    }
}
#endif
#if CC35_SIV_OTA
static void web_close_reply(int socket)
{
    /* A full lwIP close in ESTABLISHED can reset a socket with unread data,
     * discarding the early error. Queue the response and FIN first. */
    (void)lwip_shutdown(socket, SHUT_WR);
    lwip_close(socket);
}

static void web_client_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t socket;
        if (xTaskNotifyWait(0, 0, &socket, portMAX_DELAY) != pdTRUE) { continue; }
        web_client((int)socket);
        web_close_reply((int)socket);
        atomic_store(&web_busy, 0);
    }
}
#endif
static void web_task(void *arg)
{
    (void)arg;
    int listener = lwip_socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = {0}; address.sin_family = AF_INET;
    address.sin_port = PP_HTONS(80); address.sin_addr.s_addr = PP_HTONL(INADDR_ANY);
    if (listener < 0 || lwip_bind(listener, (struct sockaddr *)&address, sizeof(address)) || lwip_listen(listener, 1)) {
        if (listener >= 0) { lwip_close(listener); }
#if CC35_SIV_OTA
        vTaskDelete(web_worker);
        web_acceptor = NULL;
#endif
        web_worker = NULL;
        cc35_console_write("HTTP FAIL port=80\r\n"); vTaskDelete(NULL); return;
    }
    cc35_console_write("HTTP READY port=80\r\n");
    for (;;) {
        int client = lwip_accept(listener, NULL, NULL);
        if (client < 0) { cc35_delay_ms(10); continue; }
        struct timeval timeout = {5, 0};
        if (lwip_setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout))) {
            lwip_close(client); continue;
        }
#if CC35_SIV_OTA
        if (!atomic_exchange(&web_busy, 1)) {
            /* One task owns the parser, asset scratch and HSM for the full request. */
            xTaskNotify(web_worker, (uint32_t)client, eSetValueWithOverwrite);
        } else {
#if CC35_OTA_INSTALL
            struct timeval short_timeout = {0, 100000};
            if (!lwip_setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &short_timeout, sizeof(short_timeout))) {
                web_ota_request(client, &web_status_request, web_status_input,
                                sizeof(web_status_input), web_status_response, 1);
            }
#else
            char json[OTA_JSON_BYTES];
            ota_verify_reject(json, "busy", NULL);
            web_reply(client, 409, json);
#endif
            web_close_reply(client);
        }
#else
        web_client(client); lwip_close(client);
#endif
    }
}
int web_init(void)
{
    if (web_worker) { return 0; }
#if CC35_SIV_OTA
#if CC35_OTA_INSTALL && !CC35_OTA_LITE
    /* The install chain (request header, result JSON, PSA write into the SDK flash driver) runs on this
     * stack; 12 KiB from the PSRAM heap (about 147 KB free on the board) instead of the verify build's 8 KiB. */
    if (xTaskCreate(web_client_task, "http", 3072, NULL, 1, &web_worker) != pdPASS) { return -1; }
#else
    if (xTaskCreate(web_client_task, "http", 2048, NULL, 1, &web_worker) != pdPASS) { return -1; }
#endif
    web_acceptor = xTaskCreateStatic(web_task, "http_accept", sizeof(web_acceptor_stack) / sizeof(StackType_t),
                                    NULL, 1, web_acceptor_stack, &web_acceptor_tcb);
    if (web_acceptor) { return 0; }
    vTaskDelete(web_worker);
    web_worker = NULL;
    return -1;
#else
    return xTaskCreate(web_task, "http", 2048, NULL, 1, &web_worker) == pdPASS ? 0 : -1;
#endif
}
uint32_t web_stack_free(void)
{
    if (!web_worker) { return 0; }
    TaskStatus_t status;
    vTaskGetInfo(web_worker, &status, pdTRUE, eInvalid);
    return (uint32_t)status.usStackHighWaterMark * sizeof(StackType_t);
}
#if CC35_SIV_OTA
uint32_t web_ota_listener_stack_free(void)
{
    if (!web_acceptor) { return 0; }
    TaskStatus_t status;
    vTaskGetInfo(web_acceptor, &status, pdTRUE, eInvalid);
    return (uint32_t)status.usStackHighWaterMark * sizeof(StackType_t);
}
#endif
