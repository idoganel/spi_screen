#ifndef ASSET_SERVICE_H
#define ASSET_SERVICE_H
#include <stddef.h>
#include <stdint.h>
#define ASSET_SERVICE_JSON 40000U
int asset_service_init(void);
/* Console-task owner pumps this between lines; no HTTP task touches LVGL. */
void asset_service_poll(void);
void asset_service_refresh(void);
int asset_service_upload_pending(void);
/* HTTP-task API: begin/finish wait on a queued console request. */
void *asset_service_begin(void);
int asset_service_finish(uint32_t size, int cancel, uint32_t *crc, uint32_t *entries);
int asset_service_play(const char *id, uint32_t loops);
/* Validates/stages on the console owner; returns HTTP code and static reason. */
int asset_service_save(const char **reason);
size_t asset_service_json(char *out, size_t capacity);
#endif
