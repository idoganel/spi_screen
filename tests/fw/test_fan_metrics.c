#include "fan_metrics.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void)
{
    fan_metrics_t window;
    fan_metrics_reset(&window, 60, UINT32_MAX - 1);
    CHECK(!window.samples && !window.rpm_min && !window.rpm_max && !window.zero);
    fan_metrics_sample(&window, 2100, UINT32_MAX);
    fan_metrics_sample(&window, 0, 1);
    fan_metrics_sample(&window, 2400, 2);
    CHECK(window.samples == 3 && window.rpm_min == 0 && window.rpm_max == 2400);
    CHECK(window.rpm_sum / window.samples == 1500 && window.rpm_last == 2400);
    CHECK(window.zero == 1 && window.timeouts == 4 && window.duty == 60);
    fan_metrics_duty(&window, 60);
    fan_metrics_duty(&window, 100);
    fan_metrics_duty(&window, 60);
    CHECK(window.duty == 60 && window.duty_changes == 2);
    fan_metrics_reset(&window, window.duty, 2);
    fan_metrics_sample(&window, 1900, 2);
    CHECK(window.samples == 1 && window.rpm_min == 1900 && window.rpm_max == 1900);
    CHECK(!window.timeouts && !window.duty_changes && !window.zero);
    window.samples = UINT32_MAX - 1;
    window.rpm_sum = (uint64_t)UINT32_MAX * window.samples;
    fan_metrics_sample(&window, UINT32_MAX, 2);
    fan_metrics_sample(&window, UINT32_MAX, 2);
    CHECK(window.samples == UINT32_MAX && window.rpm_sum == (uint64_t)UINT32_MAX * UINT32_MAX);
    return 0;
}
