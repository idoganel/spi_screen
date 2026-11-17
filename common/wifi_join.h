#ifndef WIFI_JOIN_H
#define WIFI_JOIN_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t ssid[33];
    uint8_t password[64];
    unsigned ssid_len;
    unsigned password_len;
    unsigned security; /* 0 OPEN, 1 WPA2, 2 WPA3; SDK mapping is platform-only. */
} wifi_join_t;

void wifi_join_zero(void *buffer, size_t size);
/* Always consumes/erases the command, including invalid/partial credentials. */
int wifi_join_parse(char *command, wifi_join_t *join);
#endif
