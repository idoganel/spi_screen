#ifndef WIFI_H
#define WIFI_H
#include <stddef.h>
int wifi_init(void);
int wifi_command(char *line);
/* A cached, password-free snapshot; no SDK calls from HTTP. */
size_t wifi_json(char *out, size_t capacity);
#endif
