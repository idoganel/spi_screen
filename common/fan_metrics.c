#include "fan_metrics.h"

void fan_metrics_reset(fan_metrics_t *window, unsigned duty, uint32_t timeouts)
{
    *window = (fan_metrics_t){.duty = (uint8_t)duty, .previous_timeouts = timeouts};
}

void fan_metrics_sample(fan_metrics_t *window, uint32_t rpm, uint32_t timeouts)
{
    /* The producer's lifetime counter can wrap between samples. */
    window->timeouts += (uint32_t)(timeouts - window->previous_timeouts);
    window->previous_timeouts = timeouts;
    window->rpm_last = rpm;
    /* Cap the statistics at 13 years of 10 Hz samples so neither the count
     * nor the sum can wrap in an unattended window. */
    if (window->samples == UINT32_MAX) { return; }
    if (!window->samples || rpm < window->rpm_min) { window->rpm_min = rpm; }
    if (rpm > window->rpm_max) { window->rpm_max = rpm; }
    window->rpm_sum += rpm;
    window->zero += rpm == 0u;
    ++window->samples;
}

void fan_metrics_duty(fan_metrics_t *window, unsigned duty)
{
    if (window->duty != duty) {
        ++window->duty_changes;
        window->duty = (uint8_t)duty;
    }
}
