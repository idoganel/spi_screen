#ifndef ASSET_SERVICE_H
#define ASSET_SERVICE_H
#include <stddef.h>
#include <stdint.h>
#include "asset_http.h"
#define ASSET_SERVICE_JSON 40000U
int asset_service_init(void);
/* Console owner waits up to wait_ticks and returns 1 for a serviced job. */
int asset_service_poll(uint32_t wait_ticks);
void asset_service_refresh(void);
int asset_service_upload_pending(void);
/* HTTP-task API: begin/finish wait on a queued console request. */
typedef struct {
    asset_http_cursor_t cursor;
    asset_error_t result;
    uint32_t entries, finish_us;
} asset_service_upload_t;
void *asset_service_begin(void);
void asset_service_finish(asset_service_upload_t *upload, int cancel);
int asset_service_play(const char *id, uint32_t loops);
#if CC35_PLAY_STOP
/* PS1 fast stop. The play runs on the console task, so `/asset/stop` cannot wait for it.
 * The HTTP task sets a request; both play loops check it at every frame boundary, like
 * asset_service_upload_pending(). Returns 1 when a play was running. */
int asset_service_stop(void);
/* Single writer per side (HTTP task sets the request, the console task clears it), so plain
 * volatile words are enough. Inline: the default image has almost no flash headroom. */
extern volatile int asset_service_stop_flag, asset_service_play_flag;
static inline int asset_service_stop_requested(void) { return asset_service_stop_flag; }
/* Around one play: begin clears a stale request and marks the play as running. */
static inline void asset_service_play_begin(void) { asset_service_stop_flag = 0; asset_service_play_flag = 1; }
static inline void asset_service_play_end(void) { asset_service_play_flag = 0; }
#endif
/* Validates/stages on the console owner; returns HTTP code and static reason. */
int asset_service_save(const char **reason);
size_t asset_service_json(char *out, size_t capacity);
#endif
