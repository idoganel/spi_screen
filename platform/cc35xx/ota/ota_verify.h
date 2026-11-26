#ifndef OTA_VERIFY_H
#define OTA_VERIFY_H

#include "asset_http.h"

#define OTA_JSON_BYTES 280u

int ota_verify_http(int socket, const asset_http_t *request, uint8_t *input,
                    size_t offset, size_t count, char out[OTA_JSON_BYTES]);
void ota_verify_reject(char out[OTA_JSON_BYTES], const char *reason, const asset_http_t *request);
int ota_verify_video_enter(void);
void ota_verify_video_leave(void);
int ota_verify_command(const char *line);
uint32_t web_ota_listener_stack_free(void);

#endif
