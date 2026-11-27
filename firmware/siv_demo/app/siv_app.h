#ifndef SIV_APP_H
#define SIV_APP_H

#include "siv_update.h"

#define SIV_WORK_CHUNK SIV_CHUNK_MAX

extern uint8_t siv_app_work[SIV_WORK_CHUNK];
extern uint8_t siv_app_output[SIV_WORK_CHUNK];

typedef struct {
    uint32_t inactive;
    uint32_t start_us;
    uint64_t flash_us;
#if CC35_OTA_LITE
    uint32_t slowest_write_us;
    siv_version running_version;
    const char *(*peer_error)(void *peer);
    void *peer;
    const char *transport_error;
#endif
} siv_fwu_target;

#if CC35_OTA_LITE
typedef struct {
    struct {
        const char *state;
        siv_version version;
        int primary, running;
    } slot[2];
    unsigned running;
    int trial, pending;
    const char *accept_reason;
} siv_fwu_status;

void siv_app_slots(siv_fwu_status *status);
void siv_app_destination(siv_fwu_target *target, const siv_fwu_status *status);
int siv_app_flash_pause(void);
void siv_app_flash_resume(void);
#endif

uint32_t siv_app_time_us(void);
siv_fwu siv_app_updater(siv_fwu_target *target);
void siv_app_print(const char *fmt, ...);
const char *siv_app_kat(void);
const char *siv_app_bench(void);
const char *siv_app_fwu(const char *command);
void siv_app_rebooting(void);

#endif
