#ifndef OTA_VERIFY_H
#define OTA_VERIFY_H

#include "asset_http.h"

#if CC35_OTA_INSTALL
#include "siv_ota.h"
#if CC35_OTA_LITE
#define OTA_JSON_BYTES 448u
#define OTA_STATUS_BYTES 1152u
#else
/* The product result JSON also carries "stalls", and the status reply embeds it. */
#define OTA_JSON_BYTES 480u
#define OTA_STATUS_BYTES 1216u
#endif

typedef struct {
    const char *phase, *reason;
    uint32_t percent, kb_s;
} ota_lite_progress;

void ota_verify_boot(void);
void ota_verify_progress(ota_lite_progress *progress);
void ota_verify_status(char out[OTA_STATUS_BYTES]);
int ota_verify_control(siv_ota_route route, char out[OTA_JSON_BYTES]);
#if !CC35_OTA_LITE
/* POST /ota/erase: erase the inactive slot now. 200 with ms_erase, 409 for a guard reason, 500 if the erase failed. */
int ota_verify_erase(char out[OTA_JSON_BYTES]);
#endif
void ota_verify_reboot(void);
#else
#define OTA_JSON_BYTES 280u
#endif

int ota_verify_http(int socket, const asset_http_t *request, uint8_t *input,
                    size_t offset, size_t count, char out[OTA_JSON_BYTES]);
void ota_verify_reject(char out[OTA_JSON_BYTES], const char *reason, const asset_http_t *request);
int ota_verify_command(const char *line);
uint32_t web_ota_listener_stack_free(void);

#endif
