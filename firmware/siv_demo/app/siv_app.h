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
} siv_fwu_target;

uint32_t siv_app_time_us(void);
siv_fwu siv_app_updater(siv_fwu_target *target);
void siv_app_print(const char *fmt, ...);
const char *siv_app_kat(void);
const char *siv_app_bench(void);
const char *siv_app_fwu(const char *command);
void siv_app_rebooting(void);

#endif
