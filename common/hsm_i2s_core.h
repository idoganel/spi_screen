#ifndef HSM_I2S_CORE_H
#define HSM_I2S_CORE_H

#include <stdbool.h>
#include <stdint.h>

enum { HSM_I2S_CASES = 11, HSM_I2S_RATE = 44100, HSM_I2S_OP_TIMEOUT_MS = 250 };
typedef enum { HSM_I2S_NONE, HSM_I2S_CPU, HSM_I2S_CMAC, HSM_I2S_CTR,
               HSM_I2S_SHA, HSM_I2S_RNG, HSM_I2S_MIX } hsm_i2s_load_t;
typedef enum { HSM_I2S_OTHER, HSM_I2S_INVALID, HSM_I2S_RUN, HSM_I2S_SUITE,
               HSM_I2S_STATUS, HSM_I2S_STOP } hsm_i2s_command_t;
typedef enum { HSM_I2S_CLEAN, HSM_I2S_ONLY_FAULT, HSM_I2S_LOAD_FAULT,
               HSM_I2S_HSM_FAULT } hsm_i2s_verdict_t;
typedef enum { HSM_I2S_CONTINUE, HSM_I2S_DEADLINE, HSM_I2S_AUDIO_LATCH,
               HSM_I2S_USER_STOP, HSM_I2S_HSM_TIMEOUT } hsm_i2s_end_t;

typedef struct {
    hsm_i2s_load_t load;
    uint32_t bytes, seconds;
    bool lcd;
} hsm_i2s_case_t;

typedef struct {
    uint32_t samples, underruns, recoveries, errors, timeouts, drain_timeouts;
    uint32_t lcd_timeouts, lcd_cancels, idle_ticks;
} hsm_i2s_counters_t;

typedef struct {
    bool pending;
    uint32_t started;
} hsm_i2s_watch_t;

const char *hsm_i2s_load_name(hsm_i2s_load_t load);
const char *hsm_i2s_verdict_name(hsm_i2s_verdict_t verdict);
hsm_i2s_command_t hsm_i2s_parse(const char *line, hsm_i2s_case_t *request);
bool hsm_i2s_suite_case(unsigned index, uint32_t seconds, hsm_i2s_case_t *out);
hsm_i2s_load_t hsm_i2s_operation(hsm_i2s_load_t load, uint32_t op);
hsm_i2s_counters_t hsm_i2s_delta(hsm_i2s_counters_t start, hsm_i2s_counters_t end);
bool hsm_i2s_duty_matches(uint32_t control_pct, uint32_t load_pct);
hsm_i2s_verdict_t hsm_i2s_verdict(hsm_i2s_load_t load, bool hsm_fault, bool stream_fault,
                                  bool none_clean, bool cpu_clean);
bool hsm_i2s_watch_expired(uint32_t now, hsm_i2s_watch_t watch);
hsm_i2s_end_t hsm_i2s_end(uint32_t now, uint32_t started, uint32_t duration,
                          bool audio_failed, bool stop, hsm_i2s_watch_t watch);

#endif
