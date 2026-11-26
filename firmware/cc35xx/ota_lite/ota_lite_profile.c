#include "ota_lite_profile.h"
#include "bringup.h"
#include "wifi.h"
#include "wifi_join.h"
#include "ti_flash_map_config.h"
#include <ti/drivers/xmem/XMEMWFF3.h>
#include <string.h>

#define OTA_LITE_PROFILE_SECTOR 4096u
#define OTA_LITE_PROFILE_MAGIC UINT32_C(0x31504657)
#define OTA_LITE_REQUEST_MAGIC UINT32_C(0x31524657)

typedef struct {
    uint32_t magic;
    uint32_t sequence;
    wifi_join_t join; /* Empty SSID is a persisted forget operation. */
    uint32_t checksum;
} ota_lite_profile_t;

_Static_assert(sizeof(ota_lite_profile_t) <= 128, "Profile exceeds reset handoff");
static ota_lite_profile_t ota_lite_request
    __attribute__((section(".lite_profile_request"), aligned(32)));

static uint32_t ota_lite_profile_crc(const ota_lite_profile_t *profile)
{
    const uint8_t *data = (const uint8_t *)profile;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < offsetof(ota_lite_profile_t, checksum); ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static int ota_lite_profile_valid(const ota_lite_profile_t *profile, uint32_t magic)
{
    const wifi_join_t *join = &profile->join;
    return profile->magic == magic && profile->checksum == ota_lite_profile_crc(profile) &&
        join->ssid_len <= 32 && join->password_len <= 63 && join->security <= 2 &&
        (join->security == 0 ? join->password_len == 0 :
            join->password_len >= (join->security == 1 ? 8u : 1u)) &&
        (join->ssid_len != 0 || join->security == 0);
}

static char *ota_lite_profile_hex(char *out, const uint8_t *data, unsigned size)
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < size; ++i) {
        *out++ = digits[data[i] >> 4];
        *out++ = digits[data[i] & 15u];
    }
    return out;
}

static void ota_lite_profile_join(const wifi_join_t *join)
{
    static const char *const prefix[] = {"WIFI JOIN OPEN ", "WIFI JOIN WPA2 ", "WIFI JOIN WPA3 "};
    char line[256];
    strcpy(line, prefix[join->security]);
    char *out = ota_lite_profile_hex(line + strlen(line), join->ssid, join->ssid_len);
    *out++ = ' ';
    out = ota_lite_profile_hex(out, join->password, join->password_len);
    *out = '\0';
    cc35_console_write("WIFI joining saved profile\r\n");
    (void)wifi_command(line);
    wifi_join_zero(line, sizeof(line));
}

void ota_lite_profile_boot(int wifi_ready)
{
    ota_lite_profile_t requested = ota_lite_request;
    /* Consume before flash I/O. A reset during a write leaves the old sector. */
    wifi_join_zero(&ota_lite_request, sizeof(ota_lite_request));
    cc35_cache_flush();

    XMEM_Params params = {0};
    params.regionBase = vendor_specific_physical_slot_address;
    params.regionStartAddr = vendor_specific_logical_slot_address;
    params.regionSize = vendor_specific_region_size;
    XMEMWFF3_init();
    XMEM_Handle flash = params.regionSize == 2 * OTA_LITE_PROFILE_SECTOR ?
        XMEMWFF3_open(&params) : NULL;
    ota_lite_profile_t slots[2] = {0};
    int active = -1;
    int can_write = flash != NULL;
    for (unsigned i = 0; flash && i < 2; ++i) {
        if (XMEMWFF3_read(flash, i * OTA_LITE_PROFILE_SECTOR, &slots[i], sizeof(slots[i]), 0) != XMEM_STATUS_SUCCESS) {
            can_write = 0;
            continue;
        }
        if (ota_lite_profile_valid(&slots[i], OTA_LITE_PROFILE_MAGIC) &&
            (active < 0 || (int32_t)(slots[i].sequence - slots[active].sequence) > 0)) {
            active = (int)i;
        }
    }
    if (ota_lite_profile_valid(&requested, OTA_LITE_REQUEST_MAGIC)) {
        unsigned target = active == 0 ? 1u : 0u;
        unsigned offset = target * OTA_LITE_PROFILE_SECTOR;
        requested.magic = OTA_LITE_PROFILE_MAGIC;
        requested.sequence = active < 0 ? 0 : slots[active].sequence + 1u;
        requested.checksum = ota_lite_profile_crc(&requested);
        if (can_write &&
            XMEMWFF3_erase(flash, offset, OTA_LITE_PROFILE_SECTOR) == XMEM_STATUS_SUCCESS &&
            XMEMWFF3_write(flash, offset, &requested, sizeof(requested), 0) == XMEM_STATUS_SUCCESS &&
            XMEMWFF3_read(flash, offset, &slots[target], sizeof(slots[target]), 0) == XMEM_STATUS_SUCCESS &&
            memcmp(&requested, &slots[target], sizeof(requested)) == 0) {
            active = (int)target;
            if (requested.join.ssid_len == 0) {
                /* Remove the previous credential after the tombstone is durable. */
                unsigned old = (1u - target) * OTA_LITE_PROFILE_SECTOR;
                cc35_console_write(XMEMWFF3_erase(flash, old, OTA_LITE_PROFILE_SECTOR) == XMEM_STATUS_SUCCESS ?
                    "WIFI PROFILE forgotten\r\n" : "WIFI PROFILE forgotten; old sector erase failed\r\n");
            } else {
                cc35_console_write("WIFI PROFILE saved\r\n");
            }
        } else {
            cc35_console_write("WIFI PROFILE save failed\r\n");
        }
    }
    if (flash) { XMEMWFF3_close(flash); }
    if (wifi_ready && active >= 0 && slots[active].join.ssid_len) {
        ota_lite_profile_join(&slots[active].join);
    }
    wifi_join_zero(&requested, sizeof(requested));
    wifi_join_zero(slots, sizeof(slots));
}

int ota_lite_profile_command(char *line)
{
    const int save = strncmp(line, "WIFI SAVE ", 10) == 0;
    if (!save && strcmp(line, "WIFI FORGET") != 0) { return 0; }
    wifi_join_zero(&ota_lite_request, sizeof(ota_lite_request));
    if (save) {
        memcpy(line + 5, "JOIN", 4);
        if (!wifi_join_parse(line, &ota_lite_request.join)) {
            cc35_console_write("WIFI FAIL invalid profile\r\n");
            return 1;
        }
    }
    ota_lite_request.magic = OTA_LITE_REQUEST_MAGIC;
    ota_lite_request.checksum = ota_lite_profile_crc(&ota_lite_request);
    cc35_console_write("WIFI PROFILE applying on reboot\r\n");
    cc35_system_reset();
    return 1;
}
