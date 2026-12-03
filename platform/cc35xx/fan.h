#ifndef FAN_H
#define FAN_H

#include <stdint.h>
#include "fan_metrics.h"

/* 4-wire PWM fan (Delta EFC0812DB): 25 kHz PWM out on GPIO18 (GPT0 ch2), tach in on
 * GPIO10 (falling-edge GPIO interrupt timestamped at 125 kHz; the GPT1 period capture
 * never fired on the board, see fan.c). */

typedef struct {
    uint8_t duty_pct;       /* last commanded duty, 0..100 */
    uint32_t pwm_hz;        /* actual PWM frequency from the counter clock */
    uint32_t period_ticks;  /* average tach edge period, tick_hz ticks; 0 = no signal */
    uint32_t pulse_ticks;   /* always 0: edge timing gives no pulse width */
    uint32_t tick_hz;       /* timestamp clock used for the tach (125 kHz) */
    uint32_t rpm;           /* from the period; 0 when no signal */
    uint32_t timeouts;      /* measurement windows that ended with no period */
    uint32_t glitches;      /* extra (glitch) edges in the current 16-interval window */
} fan_status_t;

/* Pulses per revolution of the tach. Delta 4-wire fans give 2; verify on the bench. */
#define FAN_TACH_PPR 2u

/* Opens both timers and starts the PWM at 0 %. Returns 0 on success. */
int fan_init(void);
/* duty 0..100. Returns 0, or -1 when not initialised or out of range. */
int fan_set_duty(unsigned duty_pct);
/* Samples the tach and fills the status. Safe to call from a task at any rate. */
void fan_status(fan_status_t *out);
void fan_stats_sample(void);
void fan_stats_reset(void);
void fan_stats_snapshot(fan_metrics_t *out);
/* Latest 100 ms tach sample and current commanded duty, without reading the tach. */
void fan_stream_status(uint32_t *rpm, uint32_t *duty);
typedef struct {
    uint32_t ms, edges, pad_rpm, capture_rpm, pwm_hz, gpt_hz;
} fan_check_t;
int fan_check(unsigned ms, fan_check_t *out);
/* Bring-up diagnostics, independent of the capture configuration. */
typedef struct {
    uint32_t pad_level;     /* GPIO10 pad value right now (0/1) */
    uint32_t pad_low;       /* of `samples` pad reads, how many were low */
    uint32_t pad_edges;     /* level changes seen across `samples` reads */
    uint32_t samples;
    uint32_t cntr;          /* GPT1 counter now (moving = timer clocked) */
    uint32_t ris;           /* GPT1 raw interrupt flags */
    uint32_t ctl;           /* GPT1 CTL (mode) */
    uint32_t c0cfg;         /* GPT1 channel 0 config as programmed */
    uint32_t pullup;        /* internal pull-up on the tach pad: 0/1 */
    uint32_t c0cc;          /* GPT1 C0CC raw (period) */
    uint32_t pc0cc;         /* GPT1 PC0CC raw (pulse width) */
    uint32_t tgt;           /* GPT1 TGT (timeout target) */
    uint32_t precfg;        /* GPT1 PRECFG */
} fan_diag_t;
void fan_diag(fan_diag_t *out);
/* Switch the tach pad's internal pull-up. Only for bring-up without a rebuild. */
int fan_tach_pullup(int on);
/* Returns 1 if the line was a FAN command. */
int fan_console_command(const char *line);

#endif
