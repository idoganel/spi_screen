#ifndef SIV_APP_H
#define SIV_APP_H

#include "siv_container.h"

#define SIV_WORK_CHUNK 16384u

extern uint8_t siv_app_staged[SIV_CONTAINER_MAX];
extern uint8_t siv_app_work[SIV_WORK_CHUNK];
extern uint8_t siv_app_output[SIV_WORK_CHUNK];
void siv_app_print(const char *fmt, ...);
const char *siv_app_kat(void);
const char *siv_app_bench(void);
const char *siv_app_fwu(const char *command, const siv_container *container);
void siv_app_rebooting(void);

#endif
