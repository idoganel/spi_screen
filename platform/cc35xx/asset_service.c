#include "asset_service.h"
#include "asset_player.h"
#include "lvport.h"
#include "asset_pack.h"
#include "asset_store.h"
#include "sys_stats.h"
#include <FreeRTOS.h>
#include <task.h>
#include <queue.h>
#include <semphr.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned operation;
    asset_service_upload_t *upload;
    uint32_t loops;
    char id[32];
} asset_service_request_t;
static QueueHandle_t asset_service_queue;
static SemaphoreHandle_t asset_service_done, asset_service_lock;
static _Atomic int asset_service_pending;
#if CC35_PLAY_STOP
volatile int asset_service_stop_flag, asset_service_play_flag;
#endif
static char asset_service_snapshot[ASSET_SERVICE_JSON];
static int asset_service_paused, asset_service_active;
static void *asset_service_destination;
static const char *asset_service_save_reason;

void asset_service_refresh(void)
{
    if (!asset_service_lock) { return; }
    xSemaphoreTake(asset_service_lock, portMAX_DELAY);
    if (!asset_player_snapshot(asset_service_snapshot, sizeof(asset_service_snapshot))) {
        strcpy(asset_service_snapshot, "{\"error\":\"snapshot overflow\",\"entries\":[]}");
    }
    xSemaphoreGive(asset_service_lock);
}
int asset_service_init(void)
{
    asset_service_queue = xQueueCreate(4, sizeof(asset_service_request_t));
    asset_service_done = xSemaphoreCreateBinary(); asset_service_lock = xSemaphoreCreateMutex();
    if (!asset_service_queue || !asset_service_done || !asset_service_lock) { return -1; }
    asset_service_refresh(); return 0;
}
int asset_service_upload_pending(void) { return atomic_load(&asset_service_pending); }
#if CC35_PLAY_STOP
int asset_service_stop(void)
{
    asset_service_stop_flag = 1;
    return asset_service_play_flag;
}
#endif
size_t asset_service_json(char *out, size_t capacity)
{
    xSemaphoreTake(asset_service_lock, portMAX_DELAY);
    int n = snprintf(out, capacity, "%s", asset_service_snapshot);
    xSemaphoreGive(asset_service_lock);
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}
void *asset_service_begin(void)
{
    if (asset_player_reset_pending()) { return NULL; }
    asset_service_request_t r = {0}; r.operation = 1;
    atomic_store(&asset_service_pending, 1);
    xQueueSend(asset_service_queue, &r, portMAX_DELAY);
    xSemaphoreTake(asset_service_done, portMAX_DELAY);
    if (!asset_service_destination) { atomic_store(&asset_service_pending, 0); }
    return asset_service_destination;
}
void asset_service_finish(asset_service_upload_t *upload, int cancel)
{
    /* The HTTP worker keeps its cursor alive until the console signals done.
     * Only the pointer crosses the queue, even for a 256-entry pack. */
    asset_service_request_t r = {0}; r.operation = cancel ? 3U : 2U; r.upload = upload;
    xQueueSend(asset_service_queue, &r, portMAX_DELAY); xSemaphoreTake(asset_service_done, portMAX_DELAY);
}
int asset_service_play(const char *id, uint32_t loops)
{
    if (asset_service_upload_pending() || asset_player_reset_pending()) { return 409; }
    char pattern[80];
    snprintf(pattern, sizeof(pattern), "\"id\":\"%s\",\"type\":", id);
    xSemaphoreTake(asset_service_lock, portMAX_DELAY);
    const char *entry = strstr(asset_service_snapshot, pattern);
    unsigned type = entry ? (unsigned)(entry[strlen(pattern)] - '0') : 0;
    const char *playable = entry ? strstr(entry, "\"playable\":true") : NULL;
    const char *end = entry ? strchr(entry, '}') : NULL;
    int valid = playable && end && playable < end && (type == ASSET_VIDEO || type == ASSET_ANIM);
    xSemaphoreGive(asset_service_lock);
    if (!valid) { return 404; }
    asset_service_request_t r = {0}; r.operation = type == ASSET_VIDEO ? 4U : 5U; r.loops = loops;
    strcpy(r.id, id);
    return xQueueSend(asset_service_queue, &r, 0) == pdTRUE ? 202 : 409;
}
int asset_service_save(const char **reason)
{
    if (asset_service_upload_pending() || asset_player_reset_pending()) { *reason = "upload/reset busy"; return 409; }
    asset_service_request_t r = {0}; r.operation = 6;
    /* Also interrupts VIDEO at a frame boundary before staging the request. */
    atomic_store(&asset_service_pending, 1);
    xQueueSend(asset_service_queue, &r, portMAX_DELAY);
    xSemaphoreTake(asset_service_done, portMAX_DELAY);
    *reason = asset_service_save_reason;
    return *reason ? 409 : 202;
}
int asset_service_poll(uint32_t wait_ticks)
{
    if (!asset_service_queue) {
        if (wait_ticks) { vTaskDelay(wait_ticks); }
        return 0;
    }
    asset_service_request_t r;
    if (xQueueReceive(asset_service_queue, &r, wait_ticks) != pdTRUE) { return 0; }
    if (r.operation == 1) {
        asset_service_paused = lvport_asset_pause();
        asset_service_destination = asset_service_paused < 0 || asset_player_reset_pending() ? NULL : asset_player_receive_begin();
        asset_service_active = asset_service_destination != NULL;
        if (!asset_service_active && asset_service_paused >= 0) { lvport_asset_return(asset_service_paused); }
        asset_service_refresh(); xSemaphoreGive(asset_service_done);
    } else if (r.operation == 2 || r.operation == 3) {
        uint32_t start = sys_stats_now_us();
        r.upload->entries = 0;
        r.upload->result = r.operation == 2 && asset_service_active ?
            asset_player_receive_finish(&r.upload->cursor, &r.upload->entries) : ASSET_ERR_BOUNDS;
        if (asset_service_active) { lvport_asset_return(asset_service_paused); }
        asset_service_active = 0; asset_service_destination = NULL;
        atomic_store(&asset_service_pending, 0);
        asset_service_refresh();
        r.upload->finish_us = sys_stats_now_us() - start;
        xSemaphoreGive(asset_service_done);
    } else if (r.operation == 6) {
        int paused = lvport_asset_pause();
        asset_service_save_reason = paused < 0 ? "display unavailable" : asset_player_save_request(ASSET_STORE_SAVE);
        if (paused >= 0) { lvport_asset_return(paused); }
        atomic_store(&asset_service_pending, asset_player_reset_pending());
        xSemaphoreGive(asset_service_done);
    } else {
        /* Queued IDs belong to the source snapshot at acceptance. Uploads
         * preempt them rather than accidentally playing a replacement ID. */
        if (asset_service_upload_pending()) { return 1; }
        char command[96];
        if (r.operation == 4) { snprintf(command, sizeof(command), "ASSET PLAY %s %lu", r.id, (unsigned long)r.loops); }
        else { snprintf(command, sizeof(command), "ASSET ANIM %s", r.id); }
        (void)asset_player_command(command);
        if (r.operation == 5) { (void)lvport_console_command("LV SCENE assets"); }
        asset_service_refresh();
    }
    return 1;
}
