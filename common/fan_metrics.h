#ifndef FAN_METRICS_H
#define FAN_METRICS_H

#include <stdint.h>

typedef struct {
    uint32_t samples, rpm_min, rpm_max, rpm_last, zero, timeouts, duty_changes;
    uint8_t duty;
    uint32_t previous_timeouts;
    uint64_t rpm_sum;
} fan_metrics_t;

void fan_metrics_reset(fan_metrics_t *window, unsigned duty, uint32_t timeouts);
void fan_metrics_sample(fan_metrics_t *window, uint32_t rpm, uint32_t timeouts);
void fan_metrics_duty(fan_metrics_t *window, unsigned duty);

#endif
