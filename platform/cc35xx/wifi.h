#ifndef WIFI_H
#define WIFI_H
#include <stddef.h>
#include <stdint.h>
#if CC35_SIV_OTA
int wifi_joined(void);
#endif
#if CC35_HSM_I2S_TEST
int wifi_radio_active(void);
#endif
#if CC35_FLASH_RADIO_TEST
void wifi_health(uint32_t *associated, uint32_t *disconnects);
#endif
int wifi_init(void);
int wifi_command(char *line);
/* A cached, password-free snapshot; no SDK calls from HTTP. */
size_t wifi_json(char *out, size_t capacity);
#if CC35_OTA_INSTALL && CC35_SIV_OTA
int wifi_lite_ip(char address[16]);
#endif
#endif
