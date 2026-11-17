#include "wifi_join.h"
#include <string.h>

void wifi_join_zero(void *buffer, size_t size)
{
    volatile uint8_t *bytes = buffer;
    while (size-- != 0) {
        *bytes++ = 0;
    }
}

static int wifi_join_nibble(char byte)
{
    if (byte >= '0' && byte <= '9') return byte - '0';
    if (byte >= 'a' && byte <= 'f') return byte - 'a' + 10;
    if (byte >= 'A' && byte <= 'F') return byte - 'A' + 10;
    return -1;
}

static int wifi_join_hex(const char *hex, uint8_t *out, unsigned capacity)
{
    size_t size = strlen(hex);
    if ((size & 1) != 0 || size / 2 > capacity) return -1;
    for (size_t i = 0; i < size / 2; ++i) {
        int high = wifi_join_nibble(hex[i * 2]);
        int low = wifi_join_nibble(hex[i * 2 + 1]);
        if (high < 0 || low < 0 || (high == 0 && low == 0)) return -1;
        out[i] = (uint8_t)(high * 16 + low);
    }
    return (int)(size / 2);
}

int wifi_join_parse(char *command, wifi_join_t *join)
{
    size_t size = strlen(command);
    char *ssid = NULL;
    char *password = NULL;
    int ssid_len = -1, password_len = -1, valid = 0;
    wifi_join_zero(join, sizeof(*join));
    if (strncmp(command, "WIFI JOIN ", 10) != 0) goto done;
    ssid = command + 10;
    char *first = strchr(ssid, ' ');
    if (!first) goto done;
    *first++ = 0;
    if (strcmp(ssid, "OPEN") && strcmp(ssid, "WPA2") && strcmp(ssid, "WPA3")) {
        /* Human console form is WPA2; the tool's hex form supports spaces,
         * UTF-8, OPEN and WPA3 without quoting or logging credentials. */
        password = first;
        ssid_len = (int)strlen(ssid); password_len = (int)strlen(password);
        if (ssid_len < 1 || ssid_len > 32 || password_len < 8 || password_len > 63) goto done;
        join->security = 1;
        memcpy(join->ssid, ssid, (size_t)ssid_len);
        memcpy(join->password, password, (size_t)password_len);
        valid = 1;
        goto parsed;
    }
    ssid = first;
    password = strchr(ssid, ' ');
    if (!password) goto done;
    *password++ = 0;
    if (strcmp(command + 10, "OPEN") == 0) join->security = 0;
    else if (strcmp(command + 10, "WPA2") == 0) join->security = 1;
    else if (strcmp(command + 10, "WPA3") == 0) join->security = 2;
    else goto done;
    ssid_len = wifi_join_hex(ssid, join->ssid, 32);
    password_len = wifi_join_hex(password, join->password, 63);
    valid = ssid_len > 0 && password_len >= 0 &&
        (join->security == 0 ? password_len == 0 : password_len >= (join->security == 1 ? 8 : 1));
parsed:
    if (valid) {
        join->ssid_len = (unsigned)ssid_len;
        join->password_len = (unsigned)password_len;
    }
done:
    wifi_join_zero(command, size);
    if (!valid) wifi_join_zero(join, sizeof(*join));
    return valid;
}
